#include "../Game.hpp"

uint64_t Game::SteadyMs() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const fasnet::PlayerInfo* Game::MyPlayer() const {
    return Online.Room.Find(Online.MyId);
}

bool Game::IsHost() const {
    const auto* me = MyPlayer();
    return IsMulti && me != nullptr && me->IsHost;
}

size_t Game::LaneCount() const {
    return IsMulti ? std::max<size_t>(Online.LaneIds.size(), 1) : 1;
}

fasnet::ScoreState Game::ToScore(const JudgeData& judge) {
    fasnet::ScoreState score;
    score.Score = judge.Score;
    score.Good = judge.Good;
    score.Ok = judge.Ok;
    score.Bad = judge.Bad;
    score.Roll = judge.Roll;
    score.Combo = judge.Combo;
    score.MaxCombo = judge.MaxCombo;
    score.HitNote = judge.HitNote;
    score.Accuracy = judge.Accuracy;
    return score;
}

void Game::FromScore(JudgeData& judge, const fasnet::ScoreState& score) {
    judge.Score = score.Score;
    judge.Good = score.Good;
    judge.Ok = score.Ok;
    judge.Bad = score.Bad;
    judge.Roll = score.Roll;
    judge.Combo = score.Combo;
    judge.MaxCombo = score.MaxCombo;
    judge.HitNote = score.HitNote;
    judge.Accuracy = score.Accuracy;
}

std::string Game::OnlineUnavailable() {
#ifdef __ANDROID__
    return "Android 版では、まだオンラインで遊べません";
#else
    return fasnet::RelayRoom::Available() ? std::string() : "オンラインで遊べません (ゲームのフォルダの dll に EOSSDK-Win64-Shipping.dll があるか確かめてください)";
#endif
}

void Game::OnlineStartConnect(uint16_t port) {
    auto task = std::make_shared<OnlineConnectTask>();
    Online.Connecting = task;
    std::thread([task, port] {
        bool ok = false;
        try { ok = task->Sock.Connect(IPAddress("127.0.0.1", port)); } catch (...) {}
        task->State = ok ? 1 : 2;
        }).detach();
}

void Game::OnlineHostRoom() {
    OnlineDisconnect();
    Online.Status = OnlineUnavailable();
    if (!Online.Status.empty()) { return; }
    auto server = std::make_unique<fasnet::RoomServer>();
    if (!server->Start()) { Online.Status = "部屋を作れませんでした (この PC の中で待ち受けできません)"; return; }
    Online.Server = std::move(server);
    Online.RelayState = OnlineData::RelayUse::Hosting;
    OnlineStartConnect(Online.Server->Port());
}

void Game::OnlineJoinRoom(const std::string& text) {
    OnlineDisconnect();
    const std::string code = fasnet::NormalizeRoomCode(text);
    Online.Status = OnlineUnavailable();
    if (!Online.Status.empty()) { return; }
    if (code.empty()) { Online.Status = "部屋コードが正しくありません (例: ABCD-EFGH)"; return; }
    Online.RoomCode = code;
    Online.RelayState = OnlineData::RelayUse::Joining;
    Online.Relay.Join(code);
}

void Game::OnlineUpdateRelay() {
    using Use = OnlineData::RelayUse;
    using Phase = fasnet::RelayStatus::Phase;
    if (Online.RelayState == Use::None) { return; }
    const fasnet::RelayStatus status = Online.Relay.Status();
    if (Online.RelayState == Use::Hosting) {
        if (!IsMulti) { return; }       // 自分が入ってから部屋コードを作る
        if (status.State == Phase::Idle) {
            Online.Relay.Host(Online.Server->Port());
        }
        else if (status.State == Phase::Ready && Online.RoomCode.empty()) {
            Online.RoomCode = status.Code;
            Online.Notice = "部屋ができました。部屋コードを伝えてください (C でコピー)";
            Online.NoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        }
        else if (status.State == Phase::Failed) {
            // 部屋コードが無ければ、誰も入れない
            OnlineLost((Online.RoomCode.empty() ? "部屋を作れませんでした: " : "部屋が閉じました: ") + status.Error);
        }
    }
    else if (status.State == Phase::Failed) {
        OnlineLost(status.Error);
    }
    else if (Online.RelayState == Use::Joining && status.State == Phase::Ready) {
        Online.RelayState = Use::Guest;
        OnlineStartConnect(status.Port);
    }
}

void Game::OnlineUpdatePreview() {
    // 読み込み済みの演奏用音源を再利用する。配布された譜面・音源のファイル化や再デコードは行わない。
    if (!IsMulti || NowScene != Scene::MultiRoom || Online.Room.Phase != fasnet::RoomPhase::SongSelected
        || Online.LoadedSerial == 0 || Online.LoadedSerial != Online.Room.SongSerial || Chart.SongData.Handle == -1) {
        OnlineStopPreview();
        return;
    }
    if (Online.PreviewSerial == Online.LoadedSerial) { return; }
    OnlineStopPreview();
    Online.PreviewSerial = Online.LoadedSerial;
    const double duration = std::max(0.0, snd::TotalMs(Chart.SongData.Handle) - Chart.SongData.StartMilliseconds);
    const double start = Chart.OriginalData.DemoStart * 1000.0;
    if (duration <= 0.0) { return; }
    Chart.SongData.SetVolume(numeric::Cast<float>(Chart.OriginalData.SongVolume * (Config.SongVolume / 100.0)));
    Chart.SongData.SetCurrent(std::isfinite(start) && start >= 0.0 && start < duration ? start : 0.0);
    Chart.SongData.Play(false);
}

void Game::OnlineStopPreview() {
    if (Online.PreviewSerial == 0) { return; }
    Online.PreviewSerial = 0;
    if (Chart.SongData.Handle != -1) {
        Chart.SongData.Stop();
        Chart.SongData.SetCurrent(0.0);
    }
}

void Game::OnlineSongFailed(uint32_t serial) {
    Online.FailedSerial = serial;
    Online.Net.Send(fasnet::Msg::LoadFailed, fasnet::U32Value{ serial });
    Online.Notice = "曲を読み込めなかったため、この曲の演奏には参加できません";
    Online.NoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(10);
}

auto Game::OnlineMemberActions(uint32_t id) const -> std::vector<std::pair<MemberAction, const char*>> {
    std::vector<std::pair<MemberAction, const char*>> actions;
    if (id != Online.MyId) {
        actions.push_back({ MemberAction::Transfer, "ホストを譲る" });
        actions.push_back({ MemberAction::Kick, "退出させる" });
    }
    if (Online.Room.CanStart(true)) { actions.push_back({ MemberAction::StartNow, "準備できた人だけで始める" }); }
    return actions;
}

void Game::OnlineWipeSong() {
    OnlineStopPreview();
    if (Online.Song) {
        Online.Song->Wipe();
    }
    Online.Song.reset();
    Online.Incoming.Clear();
}

void Game::OnlineDisconnect() {
    Online.Net.Close();
    if (Online.RelayState != OnlineData::RelayUse::None) { Online.Relay.Leave(); }
    Online.RelayState = OnlineData::RelayUse::None;
    Online.Server.reset();
    Online.RoomCode.clear();
    Online.LostAt.reset();
    Online.Connecting.reset();     // 接続中のスレッドは完了後に自動で破棄される
    Online.MyId = 0;
    Online.Room = fasnet::RoomState();
    OnlineWipeSong();
    Online.LoadedSerial = 0;
    Online.FailedSerial = 0;
    Online.SongRequested = false;
    Online.RequestedAfter = 0;
    Online.StartPending = false;
    Online.LaneIds.clear();
    Online.FinishSent = false;
    Online.TransferMode = false;
    Online.Cursor = 0;
    Online.ActionTarget = 0;
    Online.RttMs = 0.0;
    Online.Status.clear();
    Online.Notice.clear();
    IsMulti = false;
}

void Game::OnlineLost(const std::string& message) {
    OnlineDisconnect();
    Online.Status = message;
    if (NowScene == Scene::Playing || NowScene == Scene::Result || NowScene == Scene::Loading || NowScene == Scene::SongSelect) {
        Chart.Init(true);
        NowScene = Scene::MultiRoom;
    }
}

void Game::OnlineUpdate() {
    OnlineUpdateRelay();
    if (Online.Connecting) {
        const int state = Online.Connecting->State.load();
        if (state == 1) {
            fasnet::SessionConfig config;
            Online.Net.Start(std::move(Online.Connecting->Sock), config);
            Online.Connecting.reset();
            Online.JoinDeadline = std::chrono::steady_clock::now()
                + std::chrono::seconds(Online.RelayState == OnlineData::RelayUse::Guest ? 40 : 15);        // 部屋コードでは、相手への道を探す時間も入る
            Online.Net.Send(fasnet::Msg::Hello, fasnet::Hello{ fasnet::ProtocolVersion, Config.PlayerName, Config.TitleName });
        }
        else if (state == 2) {
            OnlineLost(Online.Server ? "部屋を作れませんでした (この PC の中で接続できません)" : "ホストに接続できませんでした");
        }
    }
    if (!Online.Net.IsStarted()) {
        return;
    }
    // 切断の直前に届いた Reject (参加を断られた理由) を先に処理する。
    // 受け取りと確認の間に切れても取りこぼさないよう、切断の確認は受け取る前に行う
    const bool alive = Online.Net.IsAlive();
    Online.Net.Poll(OnlineInbox);
    for (const auto& msg : OnlineInbox) {
        HandleOnlineMessage(msg);
        if (!Online.Net.IsStarted()) {
            return;     // Reject などで切断した
        }
    }
    if (!alive) {
        // 部屋の側の理由 (ホストが閉じたなど) は少し遅れて届くことがあるので、参加者は 1 秒まで待つ
        const auto now = std::chrono::steady_clock::now();
        if (!Online.LostAt) { Online.LostAt = now; }
        if (!Online.Server && now - *Online.LostAt < std::chrono::seconds(1)) { return; }
        OnlineLost(!IsMulti ? "参加できませんでした (ホストが応答しません)" : "ホストが部屋を閉じたか、接続が切れました");
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (!IsMulti && now > Online.JoinDeadline) {
        OnlineLost(Online.Server ? "部屋を作れませんでした (返事がありません)" : "ホストから返事がありません (ホストの回線を確かめてください)");
        return;
    }

    // 演奏開始の同期に使う往復遅延を定期的に測る
    if (IsMulti && now - Online.LastPing > std::chrono::seconds(2)) {
        Online.LastPing = now;
        Online.Net.Send(fasnet::Msg::Ping, fasnet::U64Value{ SteadyMs() });
    }
}

void Game::HandleOnlineMessage(const fasnet::Connection::Message& msg) {
    using fasnet::Msg;
    switch (msg.Type) {
    case Msg::Welcome: {
        fasnet::Welcome welcome;
        if (fasnet::Decode(msg.Payload, welcome)) {
            Online.MyId = welcome.PlayerId;
            Online.Status.clear();
            IsMulti = true;
        }
        break;
    }
    case Msg::Reject: {
        fasnet::Text reason;
        fasnet::Decode(msg.Payload, reason);
        OnlineLost(IsMulti ? reason.Value : "参加できませんでした: " + reason.Value);    // 参加した後に届くのは、ホストに退出させられた時
        break;
    }
    case Msg::RoomState: {
        fasnet::RoomState room;
        if (fasnet::Decode(msg.Payload, room)) {
            const fasnet::RoomPhase prev = Online.Room.Phase;
            Online.Room = std::move(room);
            OnRoomChanged(prev);
        }
        break;
    }
    case Msg::SongBegin: {
        fasnet::SongInfo info;
        if (fasnet::Decode(msg.Payload, info)) {
            OnlineWipeSong();
            Online.LoadedSerial = 0;
            if (!Online.Incoming.Begin(info)) { OnlineSongFailed(info.Serial); }        // メモリが足りない
            Online.SongRequested = false;       // ほかの人の曲が選ばれた
        }
        break;
    }
    case Msg::SongChunk: {
        fasnet::SongChunk chunk;
        if (fasnet::Decode(msg.Payload, chunk)) {
            Online.Incoming.Append(chunk);      // 古い曲の残りなど、合わないチャンクは捨てる
            fasnet::crypto::SecureZero(chunk.Data);
        }
        break;
    }
    case Msg::SongEnd: {
        fasnet::U32Value serial;
        if (fasnet::Decode(msg.Payload, serial) && Online.Incoming.IsActive() && serial.Value == Online.Incoming.Info().Serial) {
            if (auto song = Online.Incoming.Take()) {
                Online.Song = std::move(*song);
            }
            else {
                Online.Incoming.Clear();
                OnlineSongFailed(serial.Value);
            }
        }
        break;
    }
    case Msg::Start: {
        fasnet::StartInfo info;
        if (fasnet::Decode(msg.Payload, info)) {
            OnOnlineStart(info.DelayMs);
        }
        break;
    }
    case Msg::Hit: {
        fasnet::HitEvent hit;
        if (fasnet::Decode(msg.Payload, hit)) {
            ApplyRemoteHit(hit);
        }
        break;
    }
    case Msg::Pong: {
        fasnet::U64Value sent;
        if (fasnet::Decode(msg.Payload, sent)) {
            const double rtt = (double)(SteadyMs() - sent.Value);
            Online.RttMs = Online.RttMs == 0.0 ? rtt : Online.RttMs * 0.8 + rtt * 0.2;
        }
        break;
    }
    default:
        break;
    }
}

void Game::OnRoomChanged(fasnet::RoomPhase prev) {
    const auto& room = Online.Room;
    if (room.Phase != fasnet::RoomPhase::SongSelected || Online.PreviewSerial != room.SongSerial) {
        OnlineStopPreview();
    }

    // 曲を送った人: 受理されたら、その通し番号で準備完了を通知する。
    // 選び直した時は、受理される前に前の曲のままの RoomState が届くことがあるため、番号が変わるまで待つ
    if (Online.SongRequested && room.Phase == fasnet::RoomPhase::SongSelected && room.SongSerial != Online.RequestedAfter) {
        Online.SongRequested = false;
        Online.LoadedSerial = room.SongSerial;
        Online.Net.Send(fasnet::Msg::Ready, fasnet::U32Value{ room.SongSerial });
    }

    // 全員の演奏が終わったらリザルトへ
    if (room.Phase == fasnet::RoomPhase::Result && NowScene == Scene::Playing && Online.FinishSent) {
        CopyRoomScores();
        NowScene = Scene::Result;
    }
    if (NowScene == Scene::Result) {
        CopyRoomScores();
    }

    // ホストが待機室に戻した (演奏の中断を含む)
    if (room.Phase == fasnet::RoomPhase::Lobby && prev != fasnet::RoomPhase::Lobby) {
        OnlineWipeSong();
        Online.LoadedSerial = 0;
        Online.StartPending = false;
        if (NowScene == Scene::Result || NowScene == Scene::Playing || NowScene == Scene::Loading) {
            Chart.Init(true);
            NowScene = Scene::MultiRoom;
        }
    }

    Online.Cursor = std::clamp(Online.Cursor, 0, std::max((int)room.Players.size() - 1, 0));
}

void Game::OnOnlineStart(uint32_t delayms) {
    if (!IsMulti || Online.LoadedSerial == 0 || Online.LoadedSerial != Online.Room.SongSerial) {
        return;     // 読み込んでいない曲では開始しない
    }
    OnlineStopPreview();
    // サーバーからの到着が片道分遅れているので、往復遅延の半分だけ早めて全員の開始を揃える
    const double wait = std::max(0.0, (double)delayms - Online.RttMs * 0.5);
    Online.StartAt = std::chrono::steady_clock::now() + std::chrono::milliseconds((int64_t)wait);
    Online.StartPending = true;
    Online.FinishSent = false;
    PrevScene = Scene::MultiRoom;
    NowScene = Scene::Playing;
}

void Game::CopyRoomScores() {
    for (size_t lane = 1; lane < Online.LaneIds.size() && lane < Chart.Judge.size(); ++lane) {
        if (const auto* player = Online.Room.Find(Online.LaneIds[lane])) {
            FromScore(Chart.Judge[lane], player->Score);
        }
    }
}
