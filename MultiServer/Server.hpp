#pragma once
// オンラインプレイのサーバーの本体: 1 ルーム (最大 4 人) の参加・曲の配布・演奏の開始と終了を管理する。
// 画面 (Main.cpp) と自動テスト (UnitTests) の両方から使う。Run() を専用のスレッドで呼び、Stop() で止める。
#include "../Library/Net.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace fasserver {
    using namespace fasnet;
    using Clock = std::chrono::steady_clock;

    constexpr auto HelloTimeout = std::chrono::seconds(10);
    constexpr auto RejectLinger = std::chrono::milliseconds(500);
    constexpr auto KickLinger = std::chrono::seconds(3);        // 曲の送信中でも理由が届くように長めに待つ
    constexpr auto PublishInterval = std::chrono::milliseconds(500);
    constexpr auto PollInterval = std::chrono::milliseconds(10);    // 新しい接続を確かめる間隔 (メッセージは届いたらすぐ処理する)
    constexpr size_t MaxConnections = 16;       // 参加前の接続も含めた上限 (接続だけを大量に開かれてもスレッドを増やさない)
    constexpr size_t MaxLogs = 200;

    struct Client {
        uint32_t Id = 0;                    // Hello を受理するまでは 0
        std::unique_ptr<Connection> Conn;
        Clock::time_point ConnectedAt = Clock::now();
        std::optional<Clock::time_point> CloseAt;   // Reject 送信後、この時刻に切断する
    };

    // ルーターのポートを開け閉めするもの (実体は Upnp.hpp。自動テストでは差し替える)。専用のスレッドから順に呼ばれる
    struct PortMapResult {
        bool Ok = false;
        std::array<uint8_t, 4> Ip{};        // 外部アドレス
        uint16_t Port = 0;                  // 外側のポート (ほかの機器が使っている時は、待ち受けポートと違うことがある)
        std::string Message;
        bool operator==(const PortMapResult&) const = default;
    };
    struct PortMapper {
        virtual ~PortMapper() = default;
        virtual PortMapResult Open(uint16_t port, const std::atomic_bool& stop) = 0;    // 開ける。開いていれば期限を延ばす
        virtual bool Close() = 0;           // 自分で開けた分だけ閉じる (閉じたら true)
    };
    enum class PortMapState { Off, Working, Open, Failed };

    struct ServerOptions {
        uint16_t Port = DefaultPort;
        std::optional<std::array<uint8_t, 4>> PublicIp;
        bool LoopbackOnly = false;      // この PC からの接続だけを受ける (自動テスト用)
        std::shared_ptr<PortMapper> Mapper;                         // ポートを自動で開ける時だけ入れる
        std::chrono::milliseconds RenewInterval = std::chrono::minutes(20);
        std::chrono::milliseconds MapRetryInterval = std::chrono::minutes(5);   // 開けられなかった時
    };

    // 画面表示用の状態 (サーバーのスレッドが書き、画面のスレッドが読む)
    struct Snapshot {
        uint64_t Serial = 0;
        bool Running = false;
        uint16_t Port = 0;
        bool HasPublic = false;
        PortMapState PortMap = PortMapState::Off;
        std::string PortMapMessage;
        std::chrono::seconds Uptime{};
        std::string Room;
        std::vector<AddressEntry> Addresses;
        std::vector<std::string> Players;
        size_t PlayerCount = 0;
        std::deque<std::string> Logs;
    };

    inline std::optional<std::array<uint8_t, 4>> ParseIPv4(const std::string& str) {
        std::array<uint8_t, 4> ip{};
        int parts = 0;
        size_t pos = 0;
        while (parts < 4) {
            size_t end = str.find('.', pos);
            const std::string part = str.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            if (part.empty() || part.size() > 3 || !std::ranges::all_of(part, [](char c) { return c >= '0' && c <= '9'; })) {
                return std::nullopt;
            }
            const int v = std::stoi(part);
            if (v > 255) { return std::nullopt; }
            ip[parts++] = (uint8_t)v;
            if (end == std::string::npos) { break; }
            pos = end + 1;
        }
        if (parts != 4 || str.find('.', pos) != std::string::npos) {
            return std::nullopt;
        }
        return ip;
    }
    inline std::optional<uint16_t> ParsePort(const std::string& str) {
        try {
            size_t pos = 0;
            const int port = std::stoi(str, &pos);
            if (pos == str.size() && port > 0 && port <= 65535) {
                return static_cast<uint16_t>(port);
            }
        }
        catch (...) {
        }
        return std::nullopt;
    }

    // この PC の IPv4 アドレス (LAN の接続先として表示するため)
    inline std::vector<std::array<uint8_t, 4>> LocalAddresses() {
        std::vector<std::array<uint8_t, 4>> out;
        char host[256]{};
        if (gethostname(host, sizeof(host)) != 0) {
            return out;
        }
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host, nullptr, &hints, &res) != 0) {
            return out;
        }
        for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
            const auto* addr = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
            std::array<uint8_t, 4> ip{};
            std::memcpy(ip.data(), &addr->sin_addr, 4);
            if (ip[0] != 127 && !(ip[0] == 169 && ip[1] == 254) && std::ranges::find(out, ip) == out.end()) {
                out.push_back(ip);
            }
        }
        freeaddrinfo(res);
        return out;
    }

    inline std::string IpText(const std::array<uint8_t, 4>& ip) {
        return std::format("{}.{}.{}.{}", ip[0], ip[1], ip[2], ip[3]);
    }

    class Server {
    public:
        explicit Server(ServerOptions options) : m_Options(std::move(options)) {}

        bool Start(std::string& error) {
            // Listen 内の Bind は失敗を無視するため (使用中のポートだと別ポートで待ち受けてしまう)、先に確認する
            if (!m_Listener.Bind(m_Options.LoopbackOnly ? IPAddress("127.0.0.1", m_Options.Port) : IPAddress(m_Options.Port)) || !m_Listener.Listen(m_Options.Port)) {
                error = std::format("ポート {} で待ち受けを開始できませんでした (他のプログラムが使用中の可能性があります)", m_Options.Port);
                return false;
            }
            BuildAddresses();
            m_StartedAt = Clock::now();
            Log(std::format("ポート {} でサーバーを開始しました", m_Options.Port));
            return true;
        }

        // Stop() が呼ばれるまで動く (専用スレッドで呼ぶ)
        void Run() {
            std::vector<Connection::Message> messages;
            std::thread mapping;
            if (m_Options.Mapper) {
                Log("ルーターのポートを自動で開けています (UPnP)");
                m_PortMap = PortMapState::Working;
                m_PublishDirty = true;
                mapping = std::thread([this] { RunPortMapping(); });
            }
            while (!m_Stop.load()) {
                // メモリ不足などで失敗しても、サーバーごと落とさずに続ける
                try {
                    AcceptClients();
                    ApplyPortMapping();

                    for (auto& client : m_Clients) {
                        client.Conn->Poll(messages);
                        for (auto& msg : messages) {
                            Handle(client, msg);
                        }
                    }

                    RemoveClosedClients();

                    if (m_Dirty) {
                        BroadcastRoom();
                        m_Dirty = false;
                        m_PublishDirty = true;
                    }
                    Publish(false);
                } catch (const std::exception& e) {
                    try { Log(std::string("エラー: ") + e.what()); } catch (...) {}
                }

                // 届いたらすぐに起きる (sleep では Windows のタイマーの粗さで最大 16ms ほど転送が遅れる)
                std::unique_lock lock(m_WakeMutex);
                m_WakeCv.wait_for(lock, PollInterval, [this] { return m_Wake; });
                m_Wake = false;
            }
            for (auto& client : m_Clients) {
                client.Conn->Close();
            }
            m_Clients.clear();
            if (mapping.joinable()) {
                mapping.join();
                if (m_MapClosed) { Log("ルーターのポートを閉じました"); }
            }
            m_PortMap = PortMapState::Off;
            Log("サーバーを停止しました");
            Publish(true);
        }
        void Stop() {
            {
                std::lock_guard lock(m_MapMutex);
                m_Stop = true;
            }
            m_MapCv.notify_all();
        }

        Snapshot GetSnapshot() const {
            std::lock_guard lock(m_SnapshotMutex);
            return m_Snapshot;
        }
        size_t PlayerCount() const {
            std::lock_guard lock(m_SnapshotMutex);
            return m_Snapshot.PlayerCount;
        }

    private:
        Welcome MakeWelcome(uint32_t id) const {
            Welcome welcome;
            welcome.PlayerId = id;
            welcome.Addresses = m_Addresses;
            return welcome;
        }

        void BuildAddresses() {
            m_Addresses.clear();
            auto add = [&](const char* label, const std::array<uint8_t, 4>& ip) {
                if (m_Addresses.size() < MaxAddresses - 1) { m_Addresses.push_back({ label, IpText(ip), m_Options.Port }); }
            };
            if (m_Options.PublicIp) {
                add("外部", *m_Options.PublicIp);
            }
            else if (m_Mapped.Ok) {
                m_Addresses.push_back({ "外部", IpText(m_Mapped.Ip), m_Mapped.Port });
            }
            for (const auto& ip : LocalAddresses()) {
                add("LAN", ip);
            }
            m_Addresses.push_back({ "この PC", "127.0.0.1", m_Options.Port });
        }

        // ------------------------------------------------------------ ポートの自動開放

        // ルーターの返事は数秒かかることがあるので、サーバーとは別のスレッドで動かす
        void RunPortMapping() {
            while (!m_Stop.load()) {
                PortMapResult result;
                try { result = m_Options.Mapper->Open(m_Options.Port, m_Stop); }
                catch (const std::exception& e) { result = {}; result.Message = e.what(); }
                const bool ok = result.Ok;
                std::unique_lock lock(m_MapMutex);
                m_MapResult = std::move(result);
                m_MapCv.wait_for(lock, ok ? m_Options.RenewInterval : m_Options.MapRetryInterval, [this] { return m_Stop.load(); });
            }
            try { m_MapClosed = m_Options.Mapper->Close(); } catch (...) {}
        }

        void ApplyPortMapping() {
            std::optional<PortMapResult> result;
            {
                std::lock_guard lock(m_MapMutex);
                result.swap(m_MapResult);
            }
            if (!result) { return; }
            const bool changed = result->Ok != m_Mapped.Ok || result->Ip != m_Mapped.Ip || result->Port != m_Mapped.Port;
            const bool first = m_PortMap == PortMapState::Working;
            const bool sametext = result->Message == m_Mapped.Message;
            m_Mapped = std::move(*result);
            m_PortMap = m_Mapped.Ok ? PortMapState::Open : PortMapState::Failed;
            m_PublishDirty = true;
            if (first || changed || (!m_Mapped.Ok && !sametext)) {      // 延長のたびに同じことを書かない
                Log(m_Mapped.Ok ? std::format("{}: {}:{}", m_Mapped.Message, IpText(m_Mapped.Ip), m_Mapped.Port)
                    : "ポートの自動開放: " + m_Mapped.Message);
            }
            if (!changed) { return; }
            BuildAddresses();
            // 先に参加している人 (ホストなど) の招待用の接続先も更新する
            for (auto& client : m_Clients) {
                if (client.Id != 0 && !client.CloseAt) { client.Conn->Send(Msg::Welcome, MakeWelcome(client.Id)); }
            }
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

        void OnLeave(uint32_t id, const char* how = " が退出しました") {
            auto pit = std::ranges::find(m_Room.Players, id, &PlayerInfo::Id);
            if (pit == m_Room.Players.end()) {
                return;
            }
            Log(pit->Name + how);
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
                    Log(next->Name + " がホストになりました");
                }
                // 配布の途中で送信元が抜けた場合は曲の選択を取り消す
                if (id == m_SongOwner && m_Song.IsActive() && !m_SongComplete) {
                    Log("曲データの送信が中断されました");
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
                        Log(player->Name + " が名前を " + name + " に変更しました");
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
                    Log(player->Name + " は曲を読み込めませんでした");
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
                        Log(next->Name + " がホストになりました");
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
                Reject(client, std::format("バージョンが一致しません (サーバー: {}, クライアント: {})", ProtocolVersion, hello.Version));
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
                player.Name = std::format("Player{}", client.Id);
            }
            player.IsHost = std::ranges::none_of(m_Room.Players, &PlayerInfo::IsHost);
            player.State = m_Room.Phase == RoomPhase::SongSelected ? PlayerState::Loading : PlayerState::Lobby;
            m_Room.Players.push_back(player);

            // 参加者にも接続先を渡し、ゲームの画面から他の人を招待できるようにする
            client.Conn->Send(Msg::Welcome, MakeWelcome(client.Id));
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
            Log(player.Name + " が参加しました");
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
                Log("メモリが足りないため曲を配布できません");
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
            Log(std::format("{} が曲を選択しました: {} ({:.1f} MB)", player.Name, info.Title, (info.ChartSize + (double)info.AudioSize) / (1024.0 * 1024.0)));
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
                Log("曲データが不正なため配布を中止しました");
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
                Log("曲データが不足しているため配布を中止しました");
                ReturnToLobby();
                return;
            }
            m_SongComplete = true;
            SendToGuests(client.Id, Msg::SongEnd, Encode(U32Value{ m_Song.Info().Serial }), true);
            Log("曲データの受信が完了しました");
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
            OnLeave(id, " をホストが退出させました");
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
            Log("演奏を開始しました: " + m_Room.Title);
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
            Log("全員の演奏が終了しました");
        }

        void BroadcastRoom() {
            const auto payload = Encode(m_Room);
            for (auto& client : m_Clients) {
                if (client.Id != 0 && !client.CloseAt) {
                    client.Conn->Send(Msg::RoomState, payload);
                }
            }
        }

        // ------------------------------------------------------------ 画面へ渡す状態

        void Log(const std::string& text) {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            m_Logs.push_back(std::format("[{:02}:{:02}:{:02}] {}", now.wHour, now.wMinute, now.wSecond, text));
            while (m_Logs.size() > MaxLogs) {
                m_Logs.pop_front();
            }
            m_PublishDirty = true;
        }

        static const char* PhaseName(RoomPhase phase) {
            switch (phase) {
            case RoomPhase::Lobby: return "待機中";
            case RoomPhase::SongSelected: return "読み込み待ち";
            case RoomPhase::Playing: return "演奏中";
            case RoomPhase::Result: return "リザルト";
            }
            return "?";
        }
        static const char* StateName(PlayerState state) {
            switch (state) {
            case PlayerState::Lobby: return "待機";
            case PlayerState::Loading: return "読込中";
            case PlayerState::Ready: return "準備完了";
            case PlayerState::Playing: return "演奏中";
            case PlayerState::Finished: return "終了";
            case PlayerState::Failed: return "読み込み失敗";
            case PlayerState::Skipped: return "次の曲から参加";
            }
            return "?";
        }

        void Publish(bool stopped) {
            const auto now = Clock::now();
            if (!stopped && !m_PublishDirty && now - m_LastPublish < PublishInterval) {
                return;
            }
            m_PublishDirty = false;
            m_LastPublish = now;

            Snapshot snap;
            snap.Running = !stopped;
            snap.Port = m_Options.Port;
            snap.HasPublic = m_Options.PublicIp.has_value() || m_Mapped.Ok;
            snap.PortMap = m_PortMap;
            snap.PortMapMessage = m_Mapped.Message;
            snap.Uptime = std::chrono::floor<std::chrono::seconds>(now - m_StartedAt);
            snap.Room = PhaseName(m_Room.Phase);
            if (m_Room.Phase != RoomPhase::Lobby) {
                snap.Room += "  " + m_Room.Title;
            }
            if (m_Song.IsActive() && !m_SongComplete) {
                snap.Room += std::format("  (曲データ受信中 {:.0f}%)", 100.0 * m_Song.Received() / std::max<size_t>(m_Song.Total(), 1));
            }
            snap.Addresses = m_Addresses;
            snap.PlayerCount = m_Room.Players.size();
            for (size_t i = 0; i < m_Room.Players.size(); ++i) {
                const auto& p = m_Room.Players[i];
                snap.Players.push_back(std::format("{}P  {}{}  [{}]{}{}", i + 1, p.IsHost ? "★ " : "", p.Name, StateName(p.State),
                    p.Title.empty() ? "" : "  〈" + p.Title + "〉",
                    m_Room.Phase == RoomPhase::Playing || m_Room.Phase == RoomPhase::Result ? std::format("  スコア {}", p.Score.Score) : ""));
            }
            snap.Logs = m_Logs;

            std::lock_guard lock(m_SnapshotMutex);
            snap.Serial = m_Snapshot.Serial + 1;
            m_Snapshot = std::move(snap);
        }

        ServerOptions m_Options;
        TCPServer m_Listener;
        std::vector<AddressEntry> m_Addresses;
        std::vector<Client> m_Clients;
        RoomState m_Room;
        SongReceiver m_Song;                // 配布中・配布済みの曲 (途中参加者にも送るためメモリに保持する)
        bool m_SongComplete = false;
        uint32_t m_SongOwner = 0;
        uint32_t m_NextId = 1;
        uint32_t m_NextSerial = 1;
        bool m_Dirty = false;
        std::atomic_bool m_Stop = false;

        std::mutex m_MapMutex;              // m_MapResult と、ポートの自動開放のスレッドを止める合図
        std::condition_variable m_MapCv;
        std::optional<PortMapResult> m_MapResult;
        bool m_MapClosed = false;           // スレッドの終了後に読む
        PortMapResult m_Mapped;             // ここから下はサーバーのスレッドだけが使う
        PortMapState m_PortMap = PortMapState::Off;

        std::mutex m_WakeMutex;             // 受信スレッドがサーバーのスレッドを起こす
        std::condition_variable m_WakeCv;
        bool m_Wake = false;

        std::deque<std::string> m_Logs;
        bool m_PublishDirty = true;
        Clock::time_point m_StartedAt = Clock::now();
        Clock::time_point m_LastPublish{};
        mutable std::mutex m_SnapshotMutex;
        Snapshot m_Snapshot;
    };
}
