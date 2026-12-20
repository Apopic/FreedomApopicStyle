// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    std::atomic_bool EndFlag = false;

    libarrier::Timer AverageTimer;
    libarrier::Timer FPSTimer;
    double BackFPS = 60;
    uint64_t NowFPS = 0;

    UpdateRate TpsCounter;
    double NowTPS = 0;
    Scene TpsScene = Scene::Null;

    // 0.5 秒ごとに回数を数えて FPS を求める
    struct RateCounter {
        uint64_t Count = 0;
        double MaxGapMs = 0;        // 区間内で最も長かった間隔
        std::chrono::steady_clock::time_point WindowStart = std::chrono::steady_clock::now();
        std::chrono::steady_clock::time_point Last = std::chrono::steady_clock::now();
        double Rate = 0;
        double LastMaxGapMs = 0;
        // 遅れたフレーム: 間隔が目標の 1 フレーム (periodms) の 1.5 倍を超えた回数 (目標が無い時は数えない)
        int Drops = 0, LastDrops = 0;
        void Tick(double periodms = 0) {
            const auto now = std::chrono::steady_clock::now();
            const double gap = std::chrono::duration<double, std::milli>(now - Last).count();
            MaxGapMs = std::max(MaxGapMs, gap);
            if (periodms > 0 && gap > periodms * 1.5) { ++Drops; }
            Last = now;
            ++Count;
            const double elapsed = std::chrono::duration<double>(now - WindowStart).count();
            if (elapsed >= 0.5) {
                Rate = Count / elapsed;
                LastMaxGapMs = MaxGapMs;
                LastDrops = Drops;
                Count = 0;
                MaxGapMs = 0;
                Drops = 0;
                WindowStart = now;
            }
        }
    };
    RateCounter FpsCounter;
    // 入力と同じスレッドで、保守処理を順に少しずつ実行する。
    std::chrono::steady_clock::time_point MaintenanceNext{};
    unsigned MaintenancePhase = 0;
    std::string DebugOverlayText;
    std::chrono::steady_clock::time_point DebugOverlayNext{};
    Scene DebugOverlayScene = Scene::Null;
    // 高速入力の描画タイミング調整に必要な、表示間隔の確認だけを行う。
    struct PresentationCadence {
        std::chrono::steady_clock::time_point LastShown = std::chrono::steady_clock::now();
        bool Frame(double periodms) {
            const auto now = std::chrono::steady_clock::now();
            const double gap = std::chrono::duration<double, std::milli>(now - LastShown).count();
            LastShown = now;
            return periodms > 0 && gap > periodms * 1.5;
        }
    } PresentCadence;

    libarrier::Timer DrawTimer;
    double BackDrawTime = 1;
    double NowDrawTime = 0;

    struct FadeData {
        gameclock::Timer Timer;
        static constexpr double Time = 0.25;
        std::optional<Scene> PendingScene;
        std::chrono::steady_clock::time_point StartedAt{};
        std::optional<std::chrono::steady_clock::time_point> FullBlackAt;
        gfx::Texture FrameGraph;    // 最後に表示した画面 (場面の切り替えでフェードする)
        void Capture(const _Skin& skin) {
            gfx::CaptureScreen(FrameGraph, skin.Info.Resolution.X, skin.Info.Resolution.Y);
        }
        void DrawPrevious(const _Skin& skin) {
            gfx::SetBlend(gfx::Blend::None);
            gfx::Box(0.0f, 0.0f, (float)skin.Info.Resolution.X, (float)skin.Info.Resolution.Y, gfx::Rgb(0, 0, 0), true);
            if (FrameGraph) { gfx::DrawTexture(FrameGraph, 0.0f, 0.0f, (float)skin.Info.Resolution.X, (float)skin.Info.Resolution.Y); }
        }
        void Draw(const _Skin& skin) {
            const auto now = gameclock::Now();
            if (!PendingScene && (!Timer.IsRunning() || Timer.GetElapsed().Second() > Time)) {
                Timer.Reset();
                return;
            }
            const double opacity = PendingScene
                ? std::clamp(std::chrono::duration<double>(now - StartedAt).count() / Time, 0.0, 1.0)
                : std::clamp(1 - Timer.GetElapsed().Second() / Time, 0.0, 1.0);
            gfx::SetBlend(gfx::Blend::Alpha, (int)(255 * opacity));
            gfx::Box((float)(0), (float)(0), (float)(skin.Info.Resolution.X), (float)(skin.Info.Resolution.Y), gfx::Rgb(0, 0, 0), true);
            gfx::SetBlend(gfx::Blend::None);
            if (PendingScene && opacity >= 1 && !FullBlackAt) { FullBlackAt = now; }
        }
    } Fade;

    void UpdateSceneFade();

    bool Init();

    void Draw();
#ifndef __ANDROID__
    // そのフレームで受け取った Raw Input のキーイベント (Proc の先頭で取り出す)
    std::vector<RawKeyboard::Event> KeyEvents;
    bool RawEventsSeen = false;     // Raw Input のキーイベントを受け取ったことがある
    int64_t LegacyHitTick = 0;      // ウィンドウのキー入力で最後に判定した時刻 (QPC)
    // Raw Input が途中で届かなくなったことの検出 (ウィンドウには押した通知が来たのに Raw Input が来ない)
    unsigned char WndKeysPrev[256]{};
    int64_t RawLastDownTick = 0;
    int64_t PendingWndDown = 0;     // まだ Raw Input で確かめられていない、ウィンドウでの押下時刻
    int64_t LastReregister = 0;
    int64_t LastHitTick = 0;
#endif

    // ウィンドウにはキーを押した通知が来たのに、少し待っても Raw Input のイベントが来ない時は、
    // Raw Input の受け取りを他に奪われた (Config の文字入力やダイアログでのフォーカスの切り替えで DxLib が登録し直すなど) とみなし、
    // ウィンドウのキー入力での判定に戻して登録し直す (届き始めたら Raw Input に戻る)
#ifndef __ANDROID__
    void CheckRawInputAlive();
    void SyncPadKeys();
    bool PadAliasHeld[5]{};         // ゲームパッドで押している ↑↓←→・Esc
#endif

#ifdef __ANDROID__
    // ファイル管理アプリから zip をインポートしたら (MainActivity.ImportSerial が増えたら)、譜面の一覧を作り直す
    int ImportSerialSeen = 0;
    int ImportCheckFrame = 0;
    bool ImportPending = false;
    void AndroidCheckImport();
#endif
    void Proc();

    // atomic なので mutex は不要
    std::atomic_bool _waitvsyncLog = false;
    void _LogUpdate(const std::atomic_bool* endflag, const std::atomic_bool* stop);
    bool GetVSyncWaitLog();

    void Main();
    void ShowCrashNotice();

    // 操作を止めずに知らせる (画面の上に数秒出す)。ReportProblem は problems.txt にも詳しく残す
    std::string NoticeText, NoticeTail;     // NoticeTail: 長くても縮めない末尾
    std::chrono::steady_clock::time_point NoticeUntil{};
    void ShowNotice(std::string text, int seconds = 8, std::string tail = {});
    void ReportProblem(const std::string& summary, const std::vector<std::string>& details);
    void DrawNotice();
    void DrawCatalogWait();
#endif // FAS_GAME_MEMBER_DECLARATIONS
