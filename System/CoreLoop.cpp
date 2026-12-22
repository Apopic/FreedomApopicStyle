#include "../Game.hpp"

#include "../Library/DebugText.hpp"
#ifndef __ANDROID__
#include <psapi.h>
#endif

bool Game::Init() {

    if (!Verify.Active) {
        std::error_code ec;
        fs::remove(GetExecutablePath() / "temp.tja", ec);
    }

#ifndef __ANDROID__
    // 初めての起動: この PC に合わせたおすすめ設定にしておく (音声デバイスはこの後で作るので、ここで決める)
    if (Config.FirstRun) {
        for (auto& change : BuildRecommendations()) {
            change.Apply();
        }
        Config.FirstRun = false;
        Config.Write();
    }
    // 複数の起動を許さない時は、名前付きミューテックスで 2 つ目の起動を止める
    if (!Config.MultiBoot) {
        static HANDLE single = CreateMutexA(nullptr, FALSE, "FreedomApopicStyle.SingleInstance");
        if (single && GetLastError() == ERROR_ALREADY_EXISTS) { return false; }
    }
#endif
    // ウィンドウはスキンを読むまで隠しておく (論理解像度はスキンの解像度。ウィンドウの大きさは最初は 1280×720)
    gfx::InitOptions window;
    window.Title = "FreedomApopicStyle";
    window.FullScreen = Config.FullScreen;
    window.VSync = Config.WaitVSync;
    window.UseGpuRenderer = Config.UseGpuRenderer;
    window.Hidden = true;
    window.IconResource = 101;      // タイトルバー・タスクバーのアイコン (FreedomApopicStyle.rc の IDI_ICON1)
    if (!gfx::Init(window) || !txt::Init()) {
        ShowErrorDialog(std::string("画面を初期化できませんでした。\n原因: ") + gfx::LastError());
        return false;
    }
    Input::GetInstance();       // ウィンドウの通知の受け取りを登録する
#ifndef __ANDROID__
    SoundDevice::GetInstance().SetDevice(
        Config.SoundDeviceType,
        Config.Exclusive,
        Config.BufferSize,
        Config.SampleRate
    );
    ApplyDarkWindowMode(((HWND)sys::NativeWindow()));
    // 背景動画は ffmpeg にデコードさせる (無ければ背景動画は表示しない)
    gfx::SetMoviePlayerPath(PathToU8(rec::FindFfmpeg(GetExecutablePath())));
#else
    snd::Init({ 48000, 0 });
#endif

    if (const int rate = gfx::RefreshRate(); rate > 0) { RefreshRate = rate; }
    BackFPS = RefreshRate;

#ifdef __ANDROID__

    JNIEnv* env;
    const ANativeActivity* NativeActivity;
    int AssetCopyState = 0;

    NativeActivity = GetNativeActivity();

    while (sys::PumpEvents() && AssetCopyState == 0) {
        gfx::Clear();

        if (NativeActivity->vm->AttachCurrentThreadAsDaemon(&env, NULL) != JNI_OK) {
            return false;
        }

        jclass jclass_MainActivity = env->GetObjectClass(NativeActivity->clazz);
        jfieldID jfieldID_mAssetCopyState = env->GetFieldID(jclass_MainActivity, "mAssetCopyState", "I");
        AssetCopyState = env->GetIntField(NativeActivity->clazz, jfieldID_mAssetCopyState);
        env->DeleteLocalRef(jclass_MainActivity);
        NativeActivity->vm->DetachCurrentThread();

        txt::Draw(txt::DefaultFont(), (float)(0), (float)(0), "スキンアセットの読み込み中", gfx::Rgb(255, 255, 255));
        gfx::Present();
    }
#endif
    Skin.Init();
    Skin.Load(Config.SkinName, Config);
    if (!Verify.Active) { EnumChartAsync(Config.SongDirectories); }     // 曲の一覧は裏で読む (曲が多くても、すぐにタイトルを出す)

#ifndef __ANDROID__
    if (Verify.Active) { return true; }     // 判定の確認: 窓を出さず、入力も受けない
    if (Script.Active) { return true; }     // 台本どおりに動かす: 窓を出さず、本物のキー入力 (Raw Input) も受けない
    gfx::SetWindowVisible(true);
    gfx::RaiseWindow();
    // 失敗した場合は従来のウィンドウメッセージによる入力判定で動作する
    RawKeyboard::GetInstance().Start(((HWND)sys::NativeWindow()));
    DiscordRpc::GetInstance().Start(DiscordAppId());
#else
    Touch.Geometry.Load(Skin, Config);
#endif
    return true;
}

void Game::UpdateSceneFade() {
    const auto now = gameclock::Now();
    if (Fade.PendingScene) {
        NowScene = MemScene;
        // 曲の一覧をまだ読んでいる時は、暗いまま待ってから選曲へ入る
        if (Fade.FullBlackAt && now - *Fade.FullBlackAt >= std::chrono::milliseconds(100) && CatalogReadyFor(*Fade.PendingScene)) {
            NowScene = *Fade.PendingScene;
            Fade.PendingScene.reset();
            Fade.FullBlackAt.reset();
        }
    }
    else if (NowScene != MemScene && MemScene != Scene::Null && MemScene != Scene::Loading
        && !(NowScene == Scene::Loading && PlayingBlackout.HideLoading)) {
        Fade.PendingScene = NowScene;
        Fade.StartedAt = now;
        Fade.FullBlackAt.reset();
        Fade.Timer.Reset();
        NowScene = MemScene;
        if (MemScene == Scene::Playing) { Chart.NowTime.Stop(); Chart.SongData.Stop(); }
    }
}

void Game::Draw() {
    ++Script.Frames;        // 台本の fps で数える

    // 目標の 1 フレームの長さ: 垂直同期ならリフレッシュレート、FPS の上限があればその値 (上限なしは数えない)
    const double framePeriod = Config.WaitVSync && (Config.FrameRate == 0 || Config.FrameRate >= RefreshRate) ? 1000.0 / std::max(RefreshRate, 1)
        : Config.FrameRate > 0 ? 1000.0 / Config.FrameRate : 0.0;
    FpsCounter.Tick(framePeriod);
    BackFPS = FpsCounter.Rate;
    FPSTimer.Start();
    DrawTimer.Start();
    struct DrawMeasurement {
        double& Average;
        libarrier::Timer& Timer;
        ~DrawMeasurement() { Average = (Average + Timer.GetElapsed().Second()) / 2; }
    } measurement{BackDrawTime, DrawTimer};

    UpdateSceneFade();
    if (Fade.PendingScene) {
        // Scene actions may already have cleared chart/editor data. Fade the
        // last presented frame instead of drawing an invalid previous scene.
        Fade.DrawPrevious(Skin);
        Fade.Draw(Skin);
        if (Fade.FullBlackAt && CatalogLoading() && (*Fade.PendingScene == Scene::SongSelect || *Fade.PendingScene == Scene::DanSelect) && !CatalogHasCharts(*Fade.PendingScene == Scene::DanSelect)) { DrawCatalogWait(); }
        return;
    }
    if (NowScene != MemScene) {
        if (MemScene == Scene::Loading && NowScene != Scene::Playing) { PlayingBlackout = {}; }

        if (NowScene == Scene::Loading) { Fade.Timer.Reset(); }
        else { Fade.Timer.Start(); }

        switch (MemScene) {
        case Scene::SongSelect:
            SongSelectEnd();
            break;
        case Scene::DanSelect:
            DanSelectEnd();
            break;
        case Scene::MultiRoom:
            MultiRoomEnd();
            break;
        case Scene::ConfigMenu:
            ConfigMenuEnd();
            break;
        case Scene::Editor:
            EditorEnd();
            break;
        case Scene::Playing:
            PlayingEnd();
            break;
        case Scene::Result:
            ResultEnd();
            break;
        }

        MemScene = NowScene;
        // 落ちた時の記録に書く情報
        crash::Set(crash::Info::Scene, std::string(magic_enum::enum_name(NowScene)) + (IsMulti ? " (オンライン)" : ""));
        crash::Set(crash::Info::Graphics, gfx::BackendName());
        crash::Set(crash::Info::Audio, snd::DeviceDescription());
        if (NowScene == Scene::Editor) { crash::Set(crash::Info::Chart, FavoriteKey(Editor.Path)); }
        else if (NowScene != Scene::Loading && NowScene != Scene::Playing && NowScene != Scene::Result) { crash::Set(crash::Info::Chart, ""); }
        // 一時的に有効にした次郎形式は、演奏・リザルトから離れたら元に戻す
        if (Config.JiroChartModeSaved && NowScene != Scene::Loading && NowScene != Scene::Playing && NowScene != Scene::Result) {
            Config.JiroChartMode = *Config.JiroChartModeSaved;
            Config.JiroChartModeSaved.reset();
        }

        switch (NowScene) {
        case Scene::Title:
            TitleInit();
            break;
        case Scene::ModeSelect:
            ModeSelectInit();
            break;
        case Scene::SongSelect:
            SongSelectInit();
            break;
        case Scene::DanSelect:
            DanSelectInit();
            break;
        case Scene::MultiRoom:
            MultiRoomInit();
            break;
        case Scene::Playing:
            PlayingInit();
            break;
        case Scene::ConfigMenu:
            ConfigMenuInit();
            break;
        case Scene::Editor:
            EditorInit();
            break;
        }
    }

    switch (NowScene) {
    case Scene::Title:
        TitleDraw();
        break;
    case Scene::ModeSelect:
        ModeSelectDraw();
        break;
    case Scene::SongSelect:
        SongSelectDraw();
        break;
    case Scene::DanSelect:
        DanSelectDraw();
        break;
    case Scene::MultiRoom:
        MultiRoomDraw();
        break;
    case Scene::Loading:
        LoadingDraw();
        break;
    case Scene::Playing:
        PlayingDraw();
        break;
    case Scene::Result:
        ResultDraw();
        break;
    case Scene::ConfigMenu:
        ConfigMenuDraw();
        break;
    case Scene::Editor:
        EditorDraw();
        break;
    }

#ifdef __ANDROID__
    if (NowScene != Scene::Editor && NowScene != Scene::SongSelect && NowScene != Scene::DanSelect) { Touch.Geometry.Draw(); }
#endif



    ReplayDraw();
    if (Config.ViewDebug && !Exporting()) {
        if (!AverageTimer.IsRunning() || AverageTimer.GetElapsed().Second() >= 0.05) {
            AverageTimer.Start();
            NowFPS = numeric::Cast<uint64_t>(BackFPS);
            NowDrawTime = BackDrawTime;
        }
        const auto debugNow = std::chrono::steady_clock::now();
        // 演奏中は譜面時刻を毎描画フレーム取得する。それ以外は 50ms ごとに更新する。
        if (NowScene == Scene::Playing || DebugOverlayText.empty() || debugNow >= DebugOverlayNext || DebugOverlayScene != NowScene) {
            DebugOverlayNext = debugNow + std::chrono::milliseconds(50);
            DebugOverlayScene = NowScene;
            char debugText[1024];
            std::string renderer = gfx::BackendName();
            std::ranges::transform(renderer, renderer.begin(), [](unsigned char ch) { return (char)std::toupper(ch); });
            if (NowScene == Scene::Playing) {
                std::snprintf(debugText, sizeof(debugText), "FPS:%llu (max %.1fms / 1 frame %.1fms / late %d)\nTPS:%.0f\nDrawTime:%.12lf\nRenderer:%s\nAudio:%s\nNowTime:%.3f\nBPM:%lf", NowFPS, FpsCounter.LastMaxGapMs, framePeriod, FpsCounter.LastDrops, NowTPS, NowDrawTime, renderer.c_str(), snd::DeviceDescription(), ChartNowTime(1) / Chart.SongSpeed, Chart.NowBPM * Chart.SongSpeed);
            }
            else {
                std::snprintf(debugText, sizeof(debugText), "FPS:%llu (max %.1fms / 1 frame %.1fms / late %d)\nTPS:%.0f\nDrawTime:%.12lf\nRenderer:%s\nAudio:%s", NowFPS, FpsCounter.LastMaxGapMs, framePeriod, FpsCounter.LastDrops, NowTPS, NowDrawTime, renderer.c_str(), snd::DeviceDescription());
            }
            DebugOverlayText = debugText;
#ifndef __ANDROID__
            if (NowScene == Scene::Editor) {
                // 譜面制作が重くなった時の手がかり: 使っているメモリと、元に戻す履歴の数
                PROCESS_MEMORY_COUNTERS memory{};
                memory.cb = sizeof(memory);
                K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
                DebugOverlayText += "\nMemory:" + std::to_string(memory.WorkingSetSize >> 20) + "MB\nUndo:" + std::to_string(Editor.Undo.size()) + " / Redo:" + std::to_string(Editor.Redo.size());
            }
#endif
        }
        debugtext::Draw(txt::DefaultFont(), 0, 0, DebugOverlayText, gfx::Rgb(255, 255, 255));
    }
    else { DebugOverlayText.clear(); }
    if (NowScene == Scene::Playing) { DrawPlayingBlackout(); }
    else if (NowScene == Scene::Loading) {
        gfx::SetBlend(gfx::Blend::None);
        gfx::Box((float)(0), (float)(0), (float)(Skin.Info.Resolution.X), (float)(Skin.Info.Resolution.Y), gfx::Rgb(0, 0, 0), true);
    }
    Fade.Draw(Skin);
    Fade.Capture(Skin);
}

#ifndef __ANDROID__
// ゲームパッドのボタンを、メニューが見ているキーの状態に写す
void Game::SyncPadKeys() {
    const uint32_t mask = GetForegroundWindow() == (HWND)sys::NativeWindow() ? RawKeyboard::GetInstance().PadMask() : 0u;
    for (int i = 0; i < gamepad::CodeCount; ++i) { __gotkeyboardinput[gamepad::FirstCode + i] = (mask >> i) & 1 ? 1 : 0; }
    // 演奏に割り当てていない十字キーは矢印キー、「戻る」に割り当てたキー・ボタンは Esc としても働く
    auto assigned = [&](int code) {
        for (int lane = 0; lane < _ConfigData::KeyLaneCount; ++lane) { if (std::ranges::find(*Config.KeyLanes(lane), code) != Config.KeyLanes(lane)->end()) { return true; } }
        return false;
    };
    const bool back = std::ranges::any_of(Config.BackInput, [](int key) { return key > 0 && key < 256 && key != VK_ESCAPE && __gotkeyboardinput[key] != 0; });
    const std::pair<int, bool> alias[] = {
        { VK_UP, (mask & gamepad::Bit(gamepad::HatUp)) && !assigned(gamepad::HatUp) },
        { VK_DOWN, (mask & gamepad::Bit(gamepad::HatDown)) && !assigned(gamepad::HatDown) },
        { VK_LEFT, (mask & gamepad::Bit(gamepad::HatLeft)) && !assigned(gamepad::HatLeft) },
        { VK_RIGHT, (mask & gamepad::Bit(gamepad::HatRight)) && !assigned(gamepad::HatRight) },
        { VK_ESCAPE, back },
    };
    for (size_t i = 0; i < std::size(alias); ++i) {
        // 変わった時だけ書く (キーボードで押している状態を毎フレーム消さないように)
        if (alias[i].second != PadAliasHeld[i]) { PadAliasHeld[i] = alias[i].second; __gotkeyboardinput[alias[i].first] = alias[i].second ? 1 : 0; }
    }
}

void Game::CheckRawInputAlive() {
    auto& raw = RawKeyboard::GetInstance();
    const int64_t now = RawKeyboard::Now();
    for (const auto& e : KeyEvents) {
        if (e.Down) { RawLastDownTick = std::max(RawLastDownTick, e.Time); }
    }
    const bool pressed = ConsumeNewKeyboardPress(__gotkeyboardinput, WndKeysPrev);
    if (!raw.IsActive() || !RawEventsSeen) {
        PendingWndDown = 0;
        return;
    }
    if (pressed && PendingWndDown == 0) {
        PendingWndDown = now;
    }
    if (PendingWndDown != 0) {
        if (RawLastDownTick >= PendingWndDown - RawKeyboard::MsToTicks(100)) {
            PendingWndDown = 0;     // Raw Input も届いている
        }
        else if (now - PendingWndDown > RawKeyboard::MsToTicks(150)) {
            PendingWndDown = 0;
            RawEventsSeen = false;  // ウィンドウのキー入力で判定する
            if (now - LastReregister > RawKeyboard::MsToTicks(2000)) {
                LastReregister = now;
                raw.Reregister();
            }
        }
    }
}

#endif
#ifdef __ANDROID__
void Game::AndroidCheckImport() {
    if (++ImportCheckFrame >= 30) {
        ImportCheckFrame = 0;
        const ANativeActivity* activity = GetNativeActivity();
        JNIEnv* env = nullptr;
        if (activity->vm->AttachCurrentThreadAsDaemon(&env, nullptr) == JNI_OK) {
            jclass cls = env->GetObjectClass(activity->clazz);
            if (jfieldID field = env->GetFieldID(cls, "ImportSerial", "I")) {
                const int serial = env->GetIntField(activity->clazz, field);
                if (serial != ImportSerialSeen) { ImportSerialSeen = serial; ImportPending = true; }
            }
            if (env->ExceptionCheck()) { env->ExceptionClear(); }
            env->DeleteLocalRef(cls);
        }
    }
    // 選曲中に一覧を作り直すと選んでいる箱が無くなるので、メニューの画面で行う
    if (ImportPending) {
        ImportPending = false;
        ChartReloadPending = true;
    }
}

#endif
void Game::Proc() {

    // Actual update intervals per second; rendering and waits count as elapsed time.
    if (TpsScene != NowScene) { TpsCounter = {}; TpsScene = NowScene; }
    TpsCounter.Tick();
    NowTPS = TpsCounter.Rate;

#ifndef __ANDROID__
    RawKeyboard::GetInstance().Drain(KeyEvents);
    if (!RawEventsSeen && !KeyEvents.empty()) {
        // Raw Input が届いた (初めて、または止まった後に再開した): ウィンドウのキー入力で判定済みの打鍵を、もう一度判定しないよう捨てる
        RawEventsSeen = true;
        std::erase_if(KeyEvents, [&](const RawKeyboard::Event& e) { return e.Time <= LegacyHitTick; });
    }
    SyncPadKeys();
    CheckRawInputAlive();
#endif
    OnlineUpdate();
    CatalogPoll();
#ifndef __ANDROID__
    ImportPoll();
    VerifyTick();
    ScriptTick();
#endif
    // 協調型の保守タスク。1 回の Proc では 1 種類だけ実行する。
    // 遅れた分をまとめて実行せず、入力・判定に実行機会を返す。
    const auto maintenanceNow = std::chrono::steady_clock::now();
    if (!Verify.Active && maintenanceNow >= MaintenanceNext) {
        MaintenanceNext = maintenanceNow + std::chrono::milliseconds(5);
        switch (MaintenancePhase++ % 3) {
        case 0: DiscordUpdate(); break;
        case 1: ChartWatchUpdate(); break;
        case 2: SkinWatchUpdate(); break;
        }
    }
#ifdef __ANDROID__
    AndroidCheckImport();
#endif

#ifdef __ANDROID__
    Touch.ExternalPressed = AndroidPollExternalInput();
    Touch.Num = GetTouchInputDownLog(Touch.List, TOUCHINPUTPOINT_MAX);
#endif

    // A requested scene is committed only after a fully black frame and its hold.
    if (Fade.PendingScene || NowScene != MemScene) { return; }
    switch (NowScene) {
    case Scene::Title:
        if (!Verify.Active) { TitleProc(); }
        break;
    case Scene::ModeSelect:
        ModeSelectProc();
        break;
    case Scene::SongSelect:
        SongSelectProc();
        break;
    case Scene::DanSelect:
        DanSelectProc();
        break;
    case Scene::MultiRoom:
        MultiRoomProc();
        break;
    case Scene::Loading:
        LoadingProc();
        break;
    case Scene::Playing:
        if (Replay.Playing) { ReplayProc(); }
        else { PlayingProc(); }
        break;
    case Scene::Result:
        ResultProc();
        break;
    case Scene::ConfigMenu:
        ConfigMenuProc();
        break;
    case Scene::Editor:
        EditorProc();
        break;
    }
}

void Game::_LogUpdate(const std::atomic_bool* endflag, const std::atomic_bool* stop) {
    // DxLib の WaitVSync は描画デバイスを参照する。別スレッドから呼ぶと
    // スキン切り替えの SetGraphMode によるデバイス再作成と競合する。
    // このスレッドは DxLib に触れず、Windows の合成タイミングだけを待つ。
    using Clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / std::clamp(RefreshRate, 1, 1000)));
    while (!*endflag && !*stop) {
        const auto before = Clock::now();
#ifndef __ANDROID__
        const bool synchronized = SUCCEEDED(DwmFlush());
        // 合成が無効、または待機せず戻る環境でも空回りさせない。
        if (!synchronized || Clock::now() - before < period / 4)
#endif
        { std::this_thread::sleep_until(before + period); }
        if (*endflag || *stop) { break; }
        _waitvsyncLog = true;
    }
}

bool Game::GetVSyncWaitLog() {
    return _waitvsyncLog.exchange(false);
}

// 前回落ちていたら、記録があることを 1 回だけ知らせる
void Game::ShowCrashNotice() {
    const fs::path log = crash::TakeNotice();
    if (log.empty()) { return; }
    const std::string text = "前回はエラーで終了しました。その時の記録を残してあります。\ncrash/" + PathToU8(log.filename());
#ifndef __ANDROID__
    if (MessageBoxU8(sys::NativeWindow(), text + "\n\nフォルダを開きますか？", "FreedomApopicStyle", MB_YESNO | MB_ICONINFORMATION) == IDYES) {
        ShellExecuteW(nullptr, L"open", log.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
#else
    ShowToast(text);
#endif
}

void Game::ShowNotice(std::string text, int seconds, std::string tail) {
    NoticeText = std::move(text);
    NoticeTail = std::move(tail);
    NoticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
#ifdef __ANDROID__
    ShowToast(NoticeText + NoticeTail);
#endif
}

// 続けられる不具合 (読めない譜面・鳴らせない音源など) を知らせる。画面には見出しだけを出し、詳しい内容は problems.txt に足す
void Game::ReportProblem(const std::string& summary, const std::vector<std::string>& details) {
    if (Verify.Active) { Verify.Lines.push_back("note " + summary); return; }      // 判定の確認では、何も書かない (結果の報告にだけ残す)
    if (Script.Active) { Script.Log.push_back("note " + summary); return; }
    const fs::path file = GetExecutablePath() / "problems.txt";
    std::error_code ec;
    // 大きくなりすぎたら、古い方を捨てる
    if (const auto size = fs::file_size(file, ec); !ec && size > 512 * 1024) {
        std::string keep;
        if (std::ifstream in(file, std::ios::binary); in) {
            in.seekg(-(std::streamoff)(256 * 1024), std::ios::end);
            keep.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (const size_t line = keep.find("\n["); line != std::string::npos) { keep.erase(0, line + 1); }
        }
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "\xEF\xBB\xBF" << keep;
    }
    const bool fresh = !fs::exists(file, ec);
    bool written = false;
    if (std::ofstream out(file, std::ios::binary | std::ios::app); out) {
        if (fresh) { out << "\xEF\xBB\xBF"; }
        char stamp[32] = "";
        const std::time_t now = std::time(nullptr);
        std::tm tm{};
#ifndef __ANDROID__
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
        out << "[" << stamp << "] " << summary << "\r\n";
        for (const auto& line : details) { out << "    " << line << "\r\n"; }
        written = out.good();
    }
    // 長い時は見出しの方を縮め、「problems.txt」の案内は必ず見えるようにする
    ShowNotice(summary, 8, written && !details.empty() ? "  (詳しくは problems.txt)" : "");
}

void Game::DrawNotice() {
    if (NoticeText.empty()) { return; }
    if (std::chrono::steady_clock::now() >= NoticeUntil) { NoticeText.clear(); return; }
#ifndef __ANDROID__
    if (Exporting()) { return; }
    const FontData& font = ConfigSmallFont();
    const float w = (float)Skin.Info.Resolution.X, lh = ConfigLineHeight();
    const std::string text = FitText(NoticeText, font.Handle, w - 48 - ConfigTextWidth(NoticeTail.c_str()), false) + NoticeTail;
    const float tw = ConfigTextWidth(text.c_str());
    const UIRect back{ (w - tw) * 0.5f - 16.0f, 6.0f, (w + tw) * 0.5f + 16.0f, 6.0f + lh * 1.5f };
    UIBox(back, gfx::Rgb(24, 16, 8), 240);
    UIBox(back, gfx::Rgb(255, 170, 40), 255, false);
    UIText(font, w * 0.5f, (back.T + back.B) * 0.5f, text, gfx::Rgb(255, 225, 150), 1);
#endif
}

// 選曲へ入る前に、曲の一覧を読み終わるのを待っている間の表示
void Game::DrawCatalogWait() {
    const size_t done = CatalogDone, total = CatalogTotal;
    std::string text = "曲を読み込んでいます…";
    if (total > 0) { text += "  " + std::to_string(std::min(done, total)) + " / " + std::to_string(total); }
    UIText(ConfigSmallFont(), (float)Skin.Info.Resolution.X * 0.5f, (float)Skin.Info.Resolution.Y * 0.5f, text, gfx::Rgb(230, 230, 235), 1);
}

void Game::Main() {
    struct CleanupGuard { Game& GameRef; ~CleanupGuard() { GameRef.Cleanup(); } } cleanup{*this};

    if (!Init()) {
        return;
    }
    if (!Verify.Active && !Script.Active) { ShowCrashNotice(); }

    libarrier::Timer WaitTimer;
    WaitTimer.Start();
    uint64_t waittime = 0;
    bool drawflag = false;
    // 高速入力: 垂直同期から FastDrawRate だけ待ってから描くが、遅れたフレームが出た時はこの割合を下げて早めに描き、
    // 遅れなければ少しずつ元へ戻す (1 度遅れると次の垂直同期にも間に合わず、しばらく半分の速さになるのを防ぐ)
    double fastScale = 1.0;
    using FrameClock = std::chrono::steady_clock;
    auto nextFrame = FrameClock::now();
    int previousTarget = -1;
    auto frameReady = [&] {
        // 垂直同期の周期以下には既存の同期処理を優先する。
        const int target = Config.WaitVSync && Config.FrameRate >= RefreshRate ? 0 : Config.FrameRate;
        if (previousTarget != target) {
            previousTarget = target;
            nextFrame = FrameClock::now();
        }
        return previousTarget == 0 || FrameClock::now() >= nextFrame;
    };
    auto beginFrame = [&] {
        if (previousTarget <= 0) return;
        const auto period = std::chrono::duration_cast<FrameClock::duration>(std::chrono::duration<double>(1.0 / previousTarget));
        const auto now = FrameClock::now();
        // 遅れたフレームを一度に取り戻さず、微小な待機誤差だけを吸収する。
        const auto tolerance = std::min(period / 20, std::chrono::duration_cast<FrameClock::duration>(std::chrono::microseconds(500)));
        nextFrame = std::max(nextFrame + period, now + period - tolerance);
    };

    // Android NDK の libc++ でも使える、例外時に停止・join する監視スレッド。
    struct VSyncThread {
        std::atomic_bool Stop = false;
        std::thread Worker;
        VSyncThread(Game& game, const std::atomic_bool* end) : Worker([this, &game, end] { game._LogUpdate(end, &Stop); }) {}
        ~VSyncThread() { Stop = true; join(); }
        void join() { if (Worker.joinable()) { Worker.join(); } }
    } thd(*this, &EndFlag);

    while (true) {

        // 1 回の Proc の間に押して離しても消えないように、続きは次の Proc に回す (書き出しと判定の確認は、Proc を画面と違う速さで呼ぶので全部処理する)
        auto order = NowScene == Scene::Playing ? sys::InputOrder::EachKey : sys::InputOrder::EachPress;
#ifndef __ANDROID__
        if (Recorder.Active) { order = sys::InputOrder::All; }
#endif
        if (!sys::PumpEvents(order) || NowScene == Scene::End) {
            EndFlag = true;
        }
        if (EndFlag) {
            break;
        }
#ifndef __ANDROID__
        if (Recorder.Active && Verify.Active) { VerifyStep(); continue; }     // 判定の確認 (画面に出さずにリプレイを進める)
        if (Recorder.Active) { RecorderStep(); continue; }      // リプレイを動画に書き出している
#endif
        if (Config.WaitVSync && Config.FastInput) {
            if (GetVSyncWaitLog() && drawflag) {
                WaitTimer.Start();
                waittime = (uint64_t)(1000000000 * Config.FastDrawRate * fastScale / RefreshRate);
                drawflag = false;
            }
            Proc();
            sys::InputTaken();
            if ((uint64_t)WaitTimer.GetElapsed().NanoSecond() > waittime && frameReady() && gfx::FrameReady()) {
                beginFrame();
                gfx::Clear();
                Draw();
#ifndef __ANDROID__
                RecorderOverlay();
#endif
                DrawNotice();
                gfx::Present(Config.FastInput);
                if (PresentCadence.Frame(1000.0 / std::max(RefreshRate, 1))) { fastScale = std::max(0.0, fastScale - 0.25); }
                else { fastScale = std::min(1.0, fastScale + 0.01); }
                WaitTimer.Reset();
                drawflag = true;
            }
        }
        else {
            if (!frameReady() || (Config.FastInput && !gfx::FrameReady())) {
                // 描画待ちの時間を入力・判定のタスクへ返す (高速入力 ON)。
                if (Config.FastInput) { Proc(); sys::InputTaken(); }
                if (!Config.FastInput) { std::this_thread::sleep_for(std::chrono::microseconds(200)); }
                continue;
            }
            beginFrame();
            gfx::Clear();
            Draw();
#ifndef __ANDROID__
            RecorderOverlay();
#endif
            DrawNotice();
            Proc();
            sys::InputTaken();
            gfx::Present(Config.FastInput);
            PresentCadence.Frame(Config.WaitVSync && (Config.FrameRate == 0 || Config.FrameRate >= RefreshRate) ? 1000.0 / std::max(RefreshRate, 1)
                : Config.FrameRate > 0 ? 1000.0 / Config.FrameRate : 0.0);
        }
    }

    thd.join();
}

Game::~Game() noexcept { Cleanup(); }

void Game::Cleanup() noexcept {
    if(CleanupDone) return;
    CleanupDone=true;
    EndFlag=true;
    const auto attempt=[](auto&& action) noexcept { try { action(); } catch(...) {} };
    attempt([&]{ Fade.FrameGraph = {}; });
    attempt([&]{ ReplayEnd(); });
    attempt([&]{ OnlineDisconnect(); });
    // Workers must finish while all referenced game state still exists.
    if(Editor.StretchCancel) *Editor.StretchCancel=true;
    attempt([&]{ if(Editor.StretchTask.valid()) Editor.StretchTask.wait(); });
    attempt([&]{ if(Editor.WaveTask.valid()) Editor.WaveTask.wait(); });
    attempt([&]{ if(Editor.EstimateTask.valid()) Editor.EstimateTask.wait(); });
    attempt([&]{ EditorAutoSave(true); });      // 保存していない譜面を残す (次に開いた時に復元できる)
    attempt([&]{ if(ChartWatchTask.valid()) ChartWatchTask.wait(); });
    attempt([&]{ if(CatalogTask.valid()) CatalogTask.wait(); });
#ifndef __ANDROID__
    ImportCancel = true;        // 取り込みは途中で止める (書きかけのファイルは次に取り込んだ時に上書きされる)
    attempt([&]{ if(ImportTask.valid()) ImportTask.wait(); });
#endif
    attempt([&]{ if(SkinWatchTask.valid()) SkinWatchTask.wait(); });
#ifndef __ANDROID__
    attempt([&]{ RecorderShutdown(); });
    attempt([&]{ RawKeyboard::GetInstance().Stop(); });
    attempt([&]{ DiscordRpc::GetInstance().Stop(); });
#endif
    if(gfx::IsInit()) {
        attempt([&]{ EditorReleaseSong(); });
        attempt([&]{ Editor.IconCache.clear(); });
        attempt([&]{ EditorStoreFolds(); });      // 開いていた譜面の折りたたみを残す
        attempt([&]{ EditorFontData.Delete(); });
        attempt([&]{ EditorPanelFontData.Delete(); });
        attempt([&]{ DemoSong.Delete(); });
        attempt([&]{ ConfigSmall.Delete(); });
        attempt([&]{ Skin.Dispose(); });
        attempt([&]{ snd::Shutdown(); });
        attempt([&]{ txt::Shutdown(); });
        attempt([&]{ gfx::Shutdown(); });
    } else {
        attempt([&]{ Skin.Dispose(); });
    }
}
