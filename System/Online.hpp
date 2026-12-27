// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    // ===================================================================== オンラインプレイ
    // 部屋を作った人のゲームの中でサーバー (fasnet::RoomServer) が動き、ほかの人は部屋コードと P2P (fasnet::RelayRoom) で入る。
    // サーバーとの通信は fasnet::Connection の送受信スレッドが行い、
    // メインスレッドは OnlineUpdate で受信済みメッセージを処理するだけにする。

    struct OnlineConnectTask {
        std::atomic<int> State = 0;     // 0: 接続中, 1: 成功, 2: 失敗
        fasnet::NetSocket Sock;
    };

    struct OnlineData {
        fasnet::Connection Net;
        std::shared_ptr<OnlineConnectTask> Connecting;
        uint32_t MyId = 0;
        fasnet::RoomState Room;
        std::string Status;                         // 接続失敗・切断などの表示
        std::optional<fasnet::SongData> Song;       // ホストから配布された曲 (メモリ上のみ。読み込み後に消去する)
        fasnet::SongReceiver Incoming;              // ストリーム受信中の曲
        int JoinMenu = 0;                           // 0: 部屋を作る, 1: 部屋コードで参加
        std::unique_ptr<fasnet::RoomServer> Server; // 自分が作った部屋のサーバー
        fasnet::RelayRoom Relay;                    // 部屋コードで遊ぶための通り道 (ポートを開けずに P2P でつなぐ)
        enum class RelayUse { None, Hosting, Joining, Guest } RelayState = RelayUse::None;     // Joining: 部屋を探している, Guest: 部屋コードで参加した
        std::string RoomCode;                       // 部屋コード (ホストは部屋ができてから)
        std::string Notice;                         // 待機室に一時的に出すお知らせ
        std::chrono::steady_clock::time_point NoticeUntil{};
        bool CodeEditing = false;                   // 部屋コードの入力中
        int CodeHandle = 0;
        uint32_t PreviewSerial = 0;                 // ロビーでプレビューを開始した曲 (演奏とは独立した状態)
        uint32_t LoadedSerial = 0;                  // 読み込み済みの曲の通し番号
        uint32_t FailedSerial = 0;                  // 読み込みに失敗した曲 (再試行しない)
        bool SongRequested = false;                 // ホストが曲を送信し、受理待ち
        uint32_t RequestedAfter = 0;                // 送信した時のルームの曲の通し番号 (これと違う番号になったら受理された)
        std::chrono::steady_clock::time_point JoinDeadline{};   // 参加の返事を待つ期限
        std::optional<std::chrono::steady_clock::time_point> LostAt;    // 切れたのに気づいた時刻 (理由が届くのを少し待つ)
        double SongSpeed = 1.0;
        bool StartPending = false;
        std::chrono::steady_clock::time_point StartAt{};
        double RttMs = 0.0;
        std::chrono::steady_clock::time_point LastPing{};
        std::vector<uint32_t> LaneIds;              // 演奏中のレーン番号 -> PlayerId (0 番は自分)
        bool FinishSent = false;
        bool TransferMode = false;                  // メンバーの操作 (移譲・退出など) の相手を選んでいる
        int Cursor = 0;
        uint32_t ActionTarget = 0;                  // 選んだ相手の PlayerId (0 なら選んでいる途中)
        int ActionCursor = 0;
    } Online;

    enum class MemberAction { Transfer, Kick, StartNow };
    // 選んだ相手にできる操作
    std::vector<std::pair<MemberAction, const char*>> OnlineMemberActions(uint32_t id) const;
    // この曲は読み込めないことをルームに伝える (ほかの人を待たせない)
    void OnlineSongFailed(uint32_t serial);

    std::vector<fasnet::Connection::Message> OnlineInbox;

    bool IsMulti = false;   // 部屋に参加している

    static uint64_t SteadyMs();
    const fasnet::PlayerInfo* MyPlayer() const;
    bool IsHost() const;
    // 演奏画面に並べるレーン数
    size_t LaneCount() const;
    static fasnet::ScoreState ToScore(const JudgeData& judge);
    static void FromScore(JudgeData& judge, const fasnet::ScoreState& score);

    // このゲームで部屋を使えない時は、その理由 (使える時は空)
    static std::string OnlineUnavailable();
    // 部屋を作ってホストになる。部屋コードは、自分が入った後にできる
    void OnlineHostRoom();
    // 部屋コードで参加する
    void OnlineJoinRoom(const std::string& text);
    void OnlineUpdateRelay();
    // この PC の中の待ち受け (自分のサーバーか、P2P の通り道) へ、裏でつなぎ始める
    void OnlineStartConnect(uint16_t port);
    void OnlineUpdatePreview();
    void OnlineStopPreview();
    void OnlineWipeSong();
    void OnlineDisconnect();
    // 接続が切れた: オンライン関連の画面にいれば待機室へ戻して理由を表示する
    void OnlineLost(const std::string& message);

    void OnlineUpdate();

    void HandleOnlineMessage(const fasnet::Connection::Message& msg);

    void OnRoomChanged(fasnet::RoomPhase prev);

    void OnOnlineStart(uint32_t delayms);

    void CopyRoomScores();

#endif // FAS_GAME_MEMBER_DECLARATIONS
