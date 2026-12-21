// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    // ===================================================================== リプレイ (Library/Replay.hpp)
    struct ReplayState {
        // 記録
        bool Recording = false;
        double LastProc = 0;                    // 前に判定の処理をした時刻
        uint64_t ChartHash = 0;                 // 読み込んだ譜面の中身
        uint32_t Seed = 0;                      // 音符の色の入れ替え
        replay::Data Record;
        // 再生
        bool Playing = false;
        bool Export = false;                    // 動画に書き出す
        bool ChartChanged = false;              // 記録した時と譜面の中身が違う
        replay::Data Source;
        size_t Next = 0;                        // 次の打撃
        std::optional<double> Step;             // 今の判定の処理に使う時刻
        double LastStep = 0;
        // 早送りと小節の移動 (ReplaySeek)
        int Speed = 1;                          // 1 / 2 / 4 / 8 倍
        bool Seeking = false;                   // 移動のために、音を出さずに判定だけを進めている
        std::chrono::steady_clock::time_point FrameAt{};
        std::vector<double> Bars;               // 小節の頭の時刻 (小さい順)
        std::chrono::steady_clock::time_point PointerAt{};      // マウスを動かした時 (操作のボタンを少しの間だけ出す)
        std::optional<replay::Data> Pending;    // 次の読み込みで始めるリプレイ
        bool PendingExport = false;
        std::optional<replay::Options> SavedOptions;
        size_t SavedCourse = 0;
        // 一覧
        bool Open = false;
        bool OnlyChart = false;                 // ChartKey の譜面だけ
        bool ConfirmDelete = false;
        std::string ChartKey;
        std::vector<replay::Entry> List;
        int Selected = 0, Top = 0;
        std::string Message;
    } Replay;

    // 判定の確認 (System/Verify.cpp): リプレイを画面に出さずに再生し、記録した時の結果と比べる
    struct VerifyState {
        bool Active = false, Running = false, Done = false;
        fs::path Folder, Report;
        std::vector<fs::path> Files;
        size_t Index = 0;
        std::string Name;                       // 今のリプレイ
        std::chrono::steady_clock::time_point StartedAt{};
        std::vector<std::string> Lines;
        int Failed = 0, ExitCode = 0;
    } Verify;
#ifndef __ANDROID__
    void VerifyBegin(const fs::path& folder, const fs::path& report);
    void VerifyTick();
    void VerifyStep();
    void VerifyResult();
    void VerifyFail(const std::string& why);
    void VerifyFinish();
#endif

    static fs::path ReplayDirectory();
    // ---- 記録 ----
    void ReplayRecordInit();                    // 曲の始まり
    void ReplayRecordHit(double now, double at, int lane, bool late);
    void ReplayRecordSave();                    // 最後まで演奏した時
    // ---- 再生 ----
    void ReplayStart(const fs::path& path, bool exporting);
    void ReplayBegin();                         // 読み込みの始め: 設定を記録した時のものに置き換える
    void ReplayEnd();                           // 設定を元に戻す
    const std::vector<replay::Hit>* ReplayHits() const;
    void ReplayProc();
    void ReplayAdvance(double now);             // now までの打撃を判定する
    bool ReplaySilent() const { return Replay.Playing && (Replay.Seeking || Replay.Speed > 1); }   // 曲を鳴らさずに進めている
    // ---- 早送りと小節の移動 ----
    // 曲の頭の状態を取っておき、戻る時はそこから目的の時刻まで判定をやり直す。だから、どう移動しても結果は変わらない
    struct ReplayStartState;
    std::shared_ptr<ReplayStartState> ReplayStartSaved;
    bool ReplayMoving() const;
    void ReplaySeekInit();                      // 曲の始まり
    void ReplaySeek(double to);                 // 譜面の時刻 (ms) へ移動する
    void ReplaySeekBar(int step);               // 前後の小節の頭へ。INT_MIN: 最初 / INT_MAX: 最後の小節
    void ReplaySetSpeed(int speed);
    void ReplaySongResume();                    // 今の位置から曲を鳴らす
    void ReplayControlProc();
    void ReplayControlDraw();
    size_t ReplayBarAt(double now) const;       // 今の小節 (1 から。最初の小節線の前は 0)
    static constexpr int ReplayControls = 5;
    UIRect ReplayControlRect(int button) const;
    bool ReplayControlShown() const;
    void ReplayDraw();                          // 「リプレイ」の表示と一覧
    // ---- 一覧 ----
    static constexpr int ReplayButtons = 6;
    std::string ReplayButtonText(int button) const;
    void ReplayPanelOpen(const std::string& chartkey);
    void ReplayPanelReload();
    void ReplayPanelAction(int button);
    void ReplayPanelProc();
    void ReplayPanelDraw();
    UIRect ReplayPanelRect() const;
    UIRect ReplayRowRect(int row) const;
    UIRect ReplayPanelButton(int button) const;
    int ReplayRows() const;
    const GraphData& ReplayOpenImage() const;
    UIRect ReplayOpenButton() const;            // 一覧を開くボタン (リザルト。Android は選曲にも)
    bool ReplayOpenButtonShown() const;
    std::string ReplaySelectedChart() const;    // 選曲で選んでいる譜面
#endif // FAS_GAME_MEMBER_DECLARATIONS
