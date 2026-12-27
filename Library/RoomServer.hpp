#pragma once
// オンラインの部屋のサーバー: 1 ルーム (最大 4 人) の参加・曲の配布・演奏の開始と終了を管理する。
// 「部屋を作る」と、作った人のゲームの中の専用のスレッドで動く。この PC の中 (127.0.0.1) だけで待ち受け、
// ほかの人は P2P の通り道 (RelayRoom) を通って入ってくる。
#include "Net.hpp"
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace fasnet {

class RoomServer {
    using Clock = std::chrono::steady_clock;
    static constexpr auto HelloTimeout = std::chrono::seconds(10);
    static constexpr auto RejectLinger = std::chrono::milliseconds(500);
    static constexpr auto KickLinger = std::chrono::seconds(3);        // 曲の送信中でも理由が届くように長めに待つ
    static constexpr auto PollInterval = std::chrono::milliseconds(10);    // 新しい接続を確かめる間隔 (メッセージは届いたらすぐ処理する)
    static constexpr size_t MaxConnections = 16;       // 参加前の接続も含めた上限 (接続だけを大量に開かれてもスレッドを増やさない)

    struct Client {
        uint32_t Id = 0;                    // Hello を受理するまでは 0
        std::unique_ptr<Connection> Conn;
        Clock::time_point ConnectedAt = Clock::now();
        std::optional<Clock::time_point> CloseAt;   // Reject 送信後、この時刻に切断する
    };

    struct Listener : TCPServer {
        uint16_t BoundPort() {
            sockaddr_in addr{};
            socklen_t size = sizeof(addr);
            return getsockname(sock(), reinterpret_cast<sockaddr*>(&addr), &size) == 0 ? ntohs(addr.sin_port) : 0;
        }
    };

public:
    RoomServer() = default;
    ~RoomServer() { Stop(); }
    RoomServer(const RoomServer&) = delete;
    RoomServer& operator=(const RoomServer&) = delete;

    // 空いているポートで待ち受けを始める
    bool Start() {
        if (m_Thread.joinable() || !m_Listener.Bind(IPAddress("127.0.0.1", 0))) { return false; }
        m_Port = m_Listener.BoundPort();
        // Listen の中の Bind は、もう済んでいるので何もしない
        if (m_Port == 0 || !m_Listener.Listen(m_Port)) { return false; }
        m_Thread = std::thread([this] { Run(); });
        return true;
    }
    uint16_t Port() const { return m_Port; }

    // 全員を切断して止める
    void Stop() {
        m_Stop = true;
        if (m_Thread.joinable()) { m_Thread.join(); }
    }

private:
    void Run() {
        std::vector<Connection::Message> messages;
        while (!m_Stop.load()) {
            // メモリ不足などで失敗しても、ゲームごと落とさずに続ける
            try {
                AcceptClients();
                for (auto& client : m_Clients) {
                    client.Conn->Poll(messages);
                    for (auto& msg : messages) { Handle(client, msg); }
                }
                RemoveClosedClients();
                if (m_Dirty) {
                    BroadcastRoom();
                    m_Dirty = false;
                }
            } catch (const std::exception&) {}

            // 届いたらすぐに起きる (sleep では Windows のタイマーの粗さで最大 16ms ほど転送が遅れる)
            std::unique_lock lock(m_WakeMutex);
            m_WakeCv.wait_for(lock, PollInterval, [this] { return m_Wake; });
            m_Wake = false;
        }
        for (auto& client : m_Clients) { client.Conn->Close(); }
        m_Clients.clear();
    }

    // ------------------------------------------------------------ 接続管理

    void AcceptClients() {
        while (auto sock = m_Listener.Accept()) {
            if (m_Clients.size() >= MaxConnections) {
                continue;       // sock を破棄して切断する
            }
            Client client;
            client.Conn = std::make_unique<Connection>();
            SessionConfig config;
            config.IsServer = true;
            config.OnEvent = [this] {
                {
                    std::lock_guard lock(m_WakeMutex);
                    m_Wake = true;
                }
                m_WakeCv.notify_one();
            };
            client.Conn->Start(NetSocket(std::move(*sock)), config);
            m_Clients.push_back(std::move(client));
        }
    }

    void Reject(Client& client, const std::string& reason) {
        client.Conn->Send(Msg::Reject, Text{ reason });
        client.CloseAt = Clock::now() + RejectLinger;
    }

    void RemoveClosedClients() {
        const auto now = Clock::now();
        for (auto it = m_Clients.begin(); it != m_Clients.end(); ) {
            bool remove = !it->Conn->IsAlive();
            if (it->CloseAt && now >= *it->CloseAt) {
                remove = true;
            }
            if (it->Id == 0 && !it->CloseAt && now - it->ConnectedAt > HelloTimeout) {
                remove = true;  // 鍵交換や Hello を済ませない接続
            }
            if (!remove) {
                ++it;
                continue;
            }
            it->Conn->Close();
            if (it->Id != 0) {
                OnLeave(it->Id);
            }
            it = m_Clients.erase(it);
        }
    }

    void OnLeave(uint32_t id) {
        auto pit = std::ranges::find(m_Room.Players, id, &PlayerInfo::Id);
        if (pit == m_Room.Players.end()) {
            return;
        }
        const bool washost = pit->IsHost;
        m_Room.Players.erase(pit);

        if (m_Room.Players.empty()) {
            ResetRoom();
        }
        else {
            if (washost) {
                // 演奏中は、演奏している人を優先する (結果の画面から戻せるように)
                auto next = std::ranges::find_if(m_Room.Players, &PlayerInfo::InPlay);
                if (next == m_Room.Players.end()) { next = m_Room.Players.begin(); }
                next->IsHost = true;
            }
            // 配布の途中で送信元が抜けた場合は曲の選択を取り消す
            if (id == m_SongOwner && m_Song.IsActive() && !m_SongComplete) {
                ReturnToLobby();
            }
            CheckAllFinished();
        }
        m_Dirty = true;
    }

    void ResetRoom() {
        m_Room = RoomState();
        ClearSong();
    }
    void ClearSong() {
        m_Song.Clear();
        m_SongComplete = false;
        m_SongOwner = 0;
    }
    void ReturnToLobby() {
        m_Room.Phase = RoomPhase::Lobby;
        m_Room.SongSerial = 0;
        m_Room.Title.clear();
        m_Room.Subtitle.clear();
        ClearSong();
        for (auto& p : m_Room.Players) {
            p.State = PlayerState::Lobby;
        }
        m_Dirty = true;
    }

    // ------------------------------------------------------------ メッセージ処理

    void Handle(Client& client, const Connection::Message& msg) {
        if (client.CloseAt) {
            return;
        }
        if (client.Id == 0) {
            if (msg.Type == Msg::Hello) {
                OnHello(client, msg.Payload);
            }
            return;     // 参加前は Hello 以外を受け付けない
        }

        PlayerInfo* player = m_Room.Find(client.Id);
        if (player == nullptr) {
            return;
        }

        switch (msg.Type) {
        case Msg::Ping:
            if (msg.Payload.size() == sizeof(uint64_t)) {
                client.Conn->Send(Msg::Pong, msg.Payload);
            }
            break;
        case Msg::SetName: {
            Text text;
            if (Decode(msg.Payload, text)) {
                std::string name = SanitizeText(text.Value, MaxNameLength);
                if (!name.empty() && name != player->Name) {
                    player->Name = std::move(name);
                    m_Dirty = true;
                }
            }
            break;
        }
        case Msg::SetTitle: {
            Text text;
            if (Decode(msg.Payload, text)) {
                std::string title = SanitizeText(text.Value, MaxNameLength);
                if (title != player->Title) {
                    player->Title = std::move(title);
                    m_Dirty = true;
                }
            }
            break;
        }
        case Msg::SongBegin:
            OnSongBegin(client, *player, msg.Payload);
            break;
        case Msg::SongChunk:
            OnSongChunk(client, msg.Payload);
            break;
        case Msg::SongEnd:
            OnSongEnd(client);
            break;
        case Msg::Ready: {
            // 読み込んだ曲の通し番号を送ってもらい、古い曲の Ready を新しい曲の分と取り違えないようにする
            U32Value serial;
            if (m_Room.Phase == RoomPhase::SongSelected && Decode(msg.Payload, serial)) {
                player->State = (serial.Value != 0 && serial.Value == m_Room.SongSerial) ? PlayerState::Ready : PlayerState::Loading;
                m_Dirty = true;
            }
            break;
        }
        case Msg::LoadFailed: {
            U32Value serial;
            if (m_Room.Phase == RoomPhase::SongSelected && Decode(msg.Payload, serial) && serial.Value == m_Room.SongSerial) {
                player->State = PlayerState::Failed;
                m_Dirty = true;
            }
            break;
        }
        case Msg::StartRequest: {
            U32Value nowait;
            if (Decode(msg.Payload, nowait)) { OnStartRequest(*player, nowait.Value != 0); }
            break;
        }
        case Msg::Kick: {
            U32Value target;
            if (player->IsHost && Decode(msg.Payload, target)) { OnKick(*player, target.Value); }
            break;      // player はもう使えない (一覧が詰められている)
        }
        case Msg::Hit:
            OnHit(client, *player, msg.Payload);
            break;
        case Msg::Finish: {
            ScoreState score;
            if (m_Room.Phase == RoomPhase::Playing && player->State == PlayerState::Playing && Decode(msg.Payload, score)) {
                player->Score = score;
                player->State = PlayerState::Finished;
                CheckAllFinished();
                m_Dirty = true;
            }
            break;
        }
        case Msg::ReturnLobby:
            if (player->IsHost) {
                ReturnToLobby();
            }
            break;
        case Msg::TransferHost: {
            U32Value target;
            if (player->IsHost && Decode(msg.Payload, target)) {
                if (PlayerInfo* next = m_Room.Find(target.Value); next != nullptr && next != player) {
                    player->IsHost = false;
                    next->IsHost = true;
                    m_Dirty = true;
                }
            }
            break;
        }
        default:
            break;  // 不明なメッセージは無視する
        }
    }

    void OnHello(Client& client, const std::vector<uint8_t>& payload) {
        Hello hello;
        if (!Decode(payload, hello)) {
            Reject(client, "不正な接続要求です");
            return;
        }
        if (hello.Version != ProtocolVersion) {
            Reject(client, VersionMismatch(hello.Version));
            return;
        }
        if (m_Room.Players.size() >= MaxPlayers) {
            Reject(client, "ルームが満員です");
            return;
        }
        if (m_Room.Phase == RoomPhase::Playing) {
            Reject(client, "演奏中のため参加できません");
            return;
        }

        client.Id = m_NextId++;
        PlayerInfo player;
        player.Id = client.Id;
        player.Name = SanitizeText(hello.Name, MaxNameLength);
        player.Title = SanitizeText(hello.Title, MaxNameLength);
        if (player.Name.empty()) {
            player.Name = "Player" + std::to_string(client.Id);
        }
        player.IsHost = std::ranges::none_of(m_Room.Players, &PlayerInfo::IsHost);
        player.State = m_Room.Phase == RoomPhase::SongSelected ? PlayerState::Loading : PlayerState::Lobby;
        m_Room.Players.push_back(player);

        client.Conn->Send(Msg::Welcome, Welcome{ client.Id });
        // 曲の配布中に参加した場合は、受信済みの分を送り、残りは届き次第転送する
        if (m_Room.Phase == RoomPhase::SongSelected && m_Song.IsActive()) {
            const SongInfo& info = m_Song.Info();
            client.Conn->Send(Msg::SongBegin, Encode(info));
            for (auto& chunk : EncodeSongChunks(info.Serial, m_Song.ChartData(), m_Song.AudioData())) {
                client.Conn->Send(Msg::SongChunk, std::move(chunk), true);
            }
            if (m_SongComplete) {
                client.Conn->Send(Msg::SongEnd, Encode(U32Value{ info.Serial }), true);
            }
        }
        m_Dirty = true;
    }

    void SendToGuests(uint32_t owner, Msg type, const std::vector<uint8_t>& payload, bool bulk) {
        for (auto& other : m_Clients) {
            if (other.Id != 0 && other.Id != owner && !other.CloseAt) {
                other.Conn->Send(type, payload, bulk);
            }
        }
    }

    void OnSongBegin(Client& client, PlayerInfo& player, const std::vector<uint8_t>& payload) {
        if (!player.IsHost || m_Room.Phase == RoomPhase::Playing) {
            return;
        }
        SongInfo info;
        if (!Decode(payload, info)) {
            return;
        }
        info.Serial = m_NextSerial++;
        info.Title = SanitizeText(info.Title, MaxTextLength);
        info.Subtitle = SanitizeText(info.Subtitle, MaxTextLength);

        ClearSong();
        if (!m_Song.Begin(info)) {
            ReturnToLobby();
            return;
        }
        m_SongOwner = client.Id;

        m_Room.Phase = RoomPhase::SongSelected;
        m_Room.SongSerial = info.Serial;
        m_Room.Title = info.Title;
        m_Room.Subtitle = info.Subtitle;
        m_Room.CourseIndex = info.CourseIndex;
        m_Room.Level = info.Level;
        m_Room.SongSpeed = info.SongSpeed;
        for (auto& p : m_Room.Players) {
            p.State = PlayerState::Loading;
            p.Score = ScoreState();
        }

        for (auto& other : m_Clients) {
            other.Conn->CancelBulk();       // 前の曲の残りは要らない
        }
        SendToGuests(client.Id, Msg::SongBegin, Encode(info), false);
        m_Dirty = true;
    }

    void OnSongChunk(Client& client, const std::vector<uint8_t>& payload) {
        if (client.Id != m_SongOwner || !m_Song.IsActive() || m_SongComplete) {
            return;
        }
        SongChunk chunk;
        if (!Decode(payload, chunk)) {
            return;
        }
        chunk.Serial = m_Song.Info().Serial;    // ホストは番号を知らないのでサーバーが付ける
        if (!m_Song.Append(chunk)) {
            ReturnToLobby();
            return;
        }
        SendToGuests(client.Id, Msg::SongChunk, Encode(chunk), true);
        crypto::SecureZero(chunk.Data);     // 進み具合の表示は Publish の間隔で更新する
    }

    void OnSongEnd(Client& client) {
        if (client.Id != m_SongOwner || !m_Song.IsActive() || m_SongComplete) {
            return;
        }
        if (!m_Song.IsComplete()) {
            ReturnToLobby();
            return;
        }
        m_SongComplete = true;
        SendToGuests(client.Id, Msg::SongEnd, Encode(U32Value{ m_Song.Info().Serial }), true);
    }

    void OnKick(const PlayerInfo& host, uint32_t id) {
        const auto client = std::ranges::find(m_Clients, id, &Client::Id);
        if (id == 0 || id == host.Id || client == m_Clients.end()) {
            return;
        }
        client->Conn->CancelBulk();
        Reject(*client, "ホストがあなたを退出させました");
        client->CloseAt = Clock::now() + KickLinger;
        client->Id = 0;
        OnLeave(id);
    }

    void OnStartRequest(const PlayerInfo& player, bool nowait) {
        if (!player.IsHost || !m_SongComplete || !m_Room.CanStart(nowait)) {
            return;
        }
        m_Room.Phase = RoomPhase::Playing;
        for (auto& p : m_Room.Players) {
            if (p.State == PlayerState::Ready) { p.State = PlayerState::Playing; }
            else if (p.State != PlayerState::Failed) { p.State = PlayerState::Skipped; }
            p.Score = ScoreState();
        }
        BroadcastRoom();        // 誰が演奏するかを、開始より先に伝える
        for (auto& client : m_Clients) {
            if (const auto* p = m_Room.Find(client.Id); p != nullptr && p->InPlay() && !client.CloseAt) {
                client.Conn->Send(Msg::Start, StartInfo{ StartDelayMs });
            }
        }
        m_Dirty = true;
    }

    void OnHit(Client& client, PlayerInfo& player, const std::vector<uint8_t>& payload) {
        if (m_Room.Phase != RoomPhase::Playing || player.State != PlayerState::Playing) {
            return;
        }
        HitEvent hit;
        if (!Decode(payload, hit)) {
            return;
        }
        hit.PlayerId = client.Id;   // 送信元を偽装させない
        player.Score = hit.Score;
        const auto relay = Encode(hit);
        for (auto& other : m_Clients) {     // 演奏に入っていない人には送らない
            if (const auto* p = m_Room.Find(other.Id); p != nullptr && p != &player && p->InPlay() && !other.CloseAt) { other.Conn->Send(Msg::Hit, relay); }
        }
    }

    void CheckAllFinished() {
        if (m_Room.Phase != RoomPhase::Playing || m_Room.Players.empty()) {
            return;
        }
        if (std::ranges::any_of(m_Room.Players, [](const PlayerInfo& p) { return p.State == PlayerState::Playing; })) {
            return;
        }
        if (std::ranges::none_of(m_Room.Players, &PlayerInfo::InPlay)) {
            ReturnToLobby();        // 演奏していた人が全員抜けた
            return;
        }
        m_Room.Phase = RoomPhase::Result;
    }

    void BroadcastRoom() {
        const auto payload = Encode(m_Room);
        for (auto& client : m_Clients) {
            if (client.Id != 0 && !client.CloseAt) {
                client.Conn->Send(Msg::RoomState, payload);
            }
        }
    }

    uint16_t m_Port = 0;
    Listener m_Listener;
    std::vector<Client> m_Clients;
    RoomState m_Room;
    SongReceiver m_Song;                // 配布中・配布済みの曲 (途中参加者にも送るためメモリに保持する)
    bool m_SongComplete = false;
    uint32_t m_SongOwner = 0;
    uint32_t m_NextId = 1;
    uint32_t m_NextSerial = 1;
    bool m_Dirty = false;
    std::atomic_bool m_Stop = false;
    std::mutex m_WakeMutex;             // メッセージが届いた時に Run を起こす
    std::condition_variable m_WakeCv;
    bool m_Wake = false;
    std::thread m_Thread;
};

}
