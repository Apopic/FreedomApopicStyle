// 設定: 項目の定義 (既定値に戻す・確認・カテゴリごとの項目)
#include "../Game.hpp"

void Game::ConfigResetItem(ConfigItem& item) {
    if (!item.Reset) { return; }
    item.Reset();
    Skin.Base->Title.SE.Ka.Play();
    ConfigChanged();
    ShowConfigMessage("「" + item.Name + "」を既定値 (" + (item.Get ? item.Get() : std::string()) + ") に戻しました" + (item.Restart ? " (再起動後に反映されます)" : ""));
}

bool Game::ConfigArmed(const std::string& key) const {
    return ConfigUI.ArmedKey == key && std::chrono::steady_clock::now() < ConfigUI.ResetArmUntil;
}

bool Game::ConfigConfirm(const std::string& key, const std::string& message) {
    if (ConfigArmed(key)) { ConfigUI.ArmedKey.clear(); ConfigUI.ResetArmUntil = {}; return true; }
    ConfigUI.ArmedKey = key;
    ConfigUI.ResetArmUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    ShowConfigMessage(message);
    return false;
}

bool Game::ConfigResetCategory(size_t ci) {
    bool restart = false;
    if (ci >= ConfigUI.Categories.size()) { return false; }
    for (auto& item : ConfigUI.Categories[ci].Items) {
        if (item.Reset) { item.Reset(); restart |= item.Restart; }
    }
    return restart;
}

void Game::BuildConfigItems() {
    auto& cats = ConfigUI.Categories;
    cats.clear();

    auto Bool = [this](std::string name, std::string help, bool& v, bool restart = false) {
        ConfigItem it;
        it.Name = std::move(name);
        it.Help = std::move(help);
        it.Type = ConfigItemType::Bool;
        it.Restart = restart;
        it.Get = [&v] { return std::string(v ? "ON" : "OFF"); };
        it.Step = [&v](int) { v = !v; };
        it.Reset = MakeConfigReset(v);
        return it;
    };
    auto Number = [this](std::string name, std::string help, auto& v, double min, double max, double step, int decimals, bool restart = false) {
        using T = std::remove_reference_t<decltype(v)>;
        ConfigItem it;
        it.Name = std::move(name);
        it.Help = std::move(help);
        it.Type = ConfigItemType::Number;
        it.Restart = restart;
        it.Get = [&v, decimals] { return FormatNumber((double)v, decimals); };
        it.Reset = MakeConfigReset(v);
        auto assign = [&v, min, max](double value) {
            value = std::clamp(value, min, max);
            if constexpr (std::is_integral_v<T>) { v = (T)std::llround(value); }
            else { v = (T)value; }
        };
        it.Step = [&v, assign, step](int dir) {
            // 浮動小数の誤差が溜まらないよう段階の倍数に丸める
            assign(std::round(((double)v + step * dir) / step) * step);
        };
        it.Set = [assign](const std::string& str) {
            const std::string_view sv = strtrim(str);
            double value = 0;
            auto result = fast_float::from_chars(sv.data(), sv.data() + sv.size(), value);
            if (sv.empty() || result.ec != std::errc() || result.ptr != sv.data() + sv.size() || !std::isfinite(value)) {
                return false;
            }
            assign(value);
            return true;
        };
        return it;
    };
    // 整数の選択肢 (一覧に無い値が設定されていても、そのまま表示して近い選択肢へ移動できる)
    auto IntChoice = [this](std::string name, std::string help, int& v, std::vector<std::pair<int, std::string>> choices, bool restart = false) {
        ConfigItem it;
        it.Name = std::move(name);
        it.Help = std::move(help);
        it.Type = ConfigItemType::Choice;
        it.Restart = restart;
        it.Reset = MakeConfigReset(v);
        it.Get = [&v, choices] {
            auto found = std::ranges::find(choices, v, &std::pair<int, std::string>::first);
            return found != choices.end() ? found->second : std::to_string(v);
        };
        it.Step = [&v, choices](int dir) {
            const int n = (int)choices.size();
            auto found = std::ranges::find(choices, v, &std::pair<int, std::string>::first);
            int index = found != choices.end() ? (int)(found - choices.begin()) : (dir > 0 ? -1 : n);
            index = ((index + (dir > 0 ? 1 : -1)) % n + n) % n;
            v = choices[index].first;
        };
        return it;
    };
    auto Text = [this](std::string name, std::string help, std::string& v, size_t maxlength, bool allowempty = false) {
        ConfigItem it;
        it.Name = std::move(name);
        it.Help = std::move(help);
        it.Type = ConfigItemType::Text;
        it.Get = [&v] { return v; };
        it.Reset = MakeConfigReset(v);
        it.Set = [&v, maxlength, allowempty](const std::string& str) {
            std::string value(strtrim(str));
            if ((value.empty() && !allowempty) || value.size() > maxlength) { return false; }
            v = std::move(value);
            return true;
        };
        return it;
    };

    // ---- ゲーム ----
    ConfigCategory game{ "ゲーム" };
    game.Items.push_back(Text("PlayerName", "演奏画面やオンラインで表示される名前", Config.PlayerName, fasnet::MaxNameLength));
    game.Items.push_back(Text("TitleName", "名前の上に表示 (空欄で非表示)", Config.TitleName, fasnet::MaxNameLength, true));
    {
        ConfigItem skin;
        skin.Name = "SkinName";
        skin.Help = "使用するスキン (設定画面を閉じた時に読み込み直す)";
        skin.Type = ConfigItemType::Choice;
        skin.Get = [this] { return Config.SkinName; };
        skin.Step = [this](int dir) {
            if (Skin.Infos.empty()) { return; }
            const int n = (int)Skin.Infos.size();
            auto found = std::ranges::find(Skin.Infos, Config.SkinName, &_Skin::SkinInfo::Name);
            int index = found != Skin.Infos.end() ? (int)(found - Skin.Infos.begin()) : 0;
            index = ((index + (dir > 0 ? 1 : -1)) % n + n) % n;
            Config.SkinName = Skin.Infos[index].Name;
        };
        skin.Reset = MakeConfigReset(Config.SkinName);
        game.Items.push_back(std::move(skin));
    }
    auto& play = game;      // 演奏の設定も同じカテゴリ
    play.Items.push_back(Bool("AutoPlay", "譜面を自動で演奏する", Config.AutoPlay));
    play.Items.push_back(Bool("PauseDisplay", "オフライン演奏中に TAB / Esc でポーズ画面を開く (オンラインでは無効)", Config.PauseDisplay));
    play.Items.push_back(Bool("TrainingMode", "小節単位で移動しながら練習する (PageUp / PageDown で移動。押し続けると速くなる)", Config.TrainingMode));
    play.Items.push_back(Bool("ReplaySave", "最後まで演奏したらリプレイを残す (選曲かリザルトの F9 で再生・動画に書き出す)", Config.ReplaySave));
    play.Items.push_back(Number("ReplayKeep", "残すリプレイの数。超えたら古いものから消す (「残す」を付けたものは消さない。オートは別に 20 個まで。0 なら消さない)", Config.ReplayKeep, 0, 100000, 10, 0));
    play.Items.push_back(Number("RandomRate", "音符の色を入れ替える割合 (%)", Config.RandomRate, 0, 100, 5, 0));
    play.Items.push_back(Number("ChartSpeed", "譜面のスクロール速度", Config.ChartSpeed, 0.1, 10.0, 0.1, 1));
    play.Items.push_back(Number("SongSpeed", "曲の再生速度", Config.SongSpeed, 0.5, 2.0, 0.05, 2));
    play.Items.push_back(Number("HiddenLevel", "判定枠の手前で音符を消す強さ", Config.HiddenLevel, 0.0, 10.0, 0.1, 1));
    play.Items.push_back(Number("SuddenLevel", "音符が判定枠の近くまで見えない強さ", Config.SuddenLevel, 0.0, 10.0, 0.1, 1));
    play.Items.push_back(Number("RollSpeed", "オートプレイ時の 1 秒あたりの連打数", Config.RollSpeed, 1, 60, 1, 0));
    play.Items.push_back(Bool("JiroChartMode", "太鼓さん次郎と同じ扱いにする (ダミーノーツ・疑似停止・分岐のタイミングなど)", Config.JiroChartMode));
#ifdef __ANDROID__
    play.Items.push_back(Number("TouchTaikoWidth", "タッチ太鼓の横幅", Config.TouchTaikoWidth, 100, 1500, 10, 0));
    play.Items.push_back(Number("TouchTaikoHeight", "タッチ太鼓の縦幅", Config.TouchTaikoHeight, 50, 1000, 10, 0));
#endif
    cats.push_back(std::move(game));

    // ---- 譜面フォルダ ----
    ConfigCategory folders{ FolderCategoryName };
    BuildFolderItems(folders.Items);
    cats.push_back(std::move(folders));

    // ---- 判定 ----
    ConfigCategory judge{ "判定" };
    judge.Items.push_back(Number("JudgeGood", "良になるずれの大きさ (ミリ秒)", Config.JudgeGood, 1, 200, 1, 0));
    judge.Items.push_back(Number("JudgeOk", "可になるずれの大きさ (ミリ秒)", Config.JudgeOk, 1, 300, 1, 0));
    judge.Items.push_back(Number("JudgeBad", "不可になるずれの大きさ (ミリ秒)", Config.JudgeBad, 1, 400, 1, 0));
    judge.Items.push_back(Number("JudgeOffset", "判定のタイミングをずらす (ミリ秒。正で遅く叩く)", Config.JudgeOffset, -500, 500, 1, 0));
    judge.Items.push_back(Number("SongOffset", "音源の再生タイミングをずらす (ミリ秒)", Config.SongOffset, -2000, 2000, 1, 0));
    judge.Items.push_back(Number("ChartOffset", "音符の時刻をずらす (ミリ秒。正で遅く)", Config.ChartOffset, -2000, 2000, 1, 0));
    {
        ConfigItem calib;
        calib.Name = "AutoOffset";
        calib.Help = "テスト譜面を演奏画面で叩き、クリック音とのずれの平均だけ判定オフセットを動かす";
        calib.Type = ConfigItemType::Action;
        // 調整した後は、その結果 (判定オフセットがどう変わったか) を値の欄に出しておく
        calib.Get = [this] { return Calib.LastResult.empty() ? std::string("テスト譜面で調整…") : Calib.LastResult; };
        calib.Step = [this](int) { AutoAdjustOffset(); };
        judge.Items.push_back(std::move(calib));
    }
    cats.push_back(std::move(judge));

    // ---- 表示 ----
    ConfigCategory view{ "画面と音" };
    {
        ConfigItem recommend;
        recommend.Name = "Recommended";
        recommend.Help = "この端末に合わせて表示・サウンド・動画を設定し、演奏で測ったずれから判定オフセットを決める";
        recommend.Type = ConfigItemType::Action;
        recommend.Get = [] { return std::string("この端末に合わせて設定…"); };
        recommend.Step = [this](int) { OpenRecommendPanel(); };
        view.Items.push_back(std::move(recommend));
    }
    view.Items.push_back(Bool("ScoreMeter", "判定のずれをメーターで表示する", Config.ScoreMeter));
    view.Items.push_back(Bool("KeyMapView", "演奏中のキーマップを表示する (オート時は押下表示なし)", Config.KeyMapView));
    view.Items.push_back(Number("BGBrightness", "BGMOVIE の明るさ (0 で表示しない)", Config.BGBrightness, 0, 100, 5, 0));
    view.Items.push_back(Bool("HitNoteDisp", "叩いた音符を魂ゲージへ飛ばす演出", Config.HitNoteDisp));
    view.Items.push_back(Number("FrameRate", "目標 FPS (0: 制限なし / 垂直同期設定に従う、1～1000: 上限)。垂直同期 ON 時はモニターの上限にも従う", Config.FrameRate, 0, 1000, 1, 0));
    view.Items.push_back(Bool("FrameCountTimer", "描画フレームに合わせて譜面の時間を進める", Config.FrameCountTimer));
    view.Items.push_back(Number("FrameExtendRate", "フレーム単位の時間の細かさ", Config.FrameExtendRate, 0.1, 8.0, 0.1, 1));
    view.Items.push_back(Bool("FastInput", "描画を待たずに入力を処理する (垂直同期が ON の時のみ)", Config.FastInput));
    view.Items.push_back(Number("FastDrawRate", "高速入力時に垂直同期から描画を始めるまでの割合", Config.FastDrawRate, 0.0, 1.0, 0.05, 2));
#ifndef __ANDROID__
    view.Items.push_back(Bool("WaitVSync", "モニターのリフレッシュレートに合わせて描画する", Config.WaitVSync, true));
    view.Items.push_back(Bool("FullScreen", "全画面で起動する", Config.FullScreen, true));
    view.Items.push_back(Bool("MultiBoot", "複数のウィンドウで同時に起動できるようにする", Config.MultiBoot, true));
#endif
    view.Items.push_back(Bool("ViewDebug", "FPS や内部の時間を表示する", Config.ViewDebug));
    view.Items.push_back(Bool("UseGpuRenderer", "SDL3 版 (Android) のみ: SDL GPU で描画する (Windows 版は常に Direct3D 12)", Config.UseGpuRenderer, true));

    // ---- サウンド ----
    auto& sound = view;
    sound.Items.push_back(Number("SongVolume", "曲の音量 (%)", Config.SongVolume, 0, 100, 1, 0));
    sound.Items.push_back(Number("SEVolume", "ドン・カッなどの効果音の音量 (%)", Config.SEVolume, 0, 100, 1, 0));
#ifndef __ANDROID__
    sound.Items.push_back(IntChoice("SoundDeviceType", "音声の出力方式", Config.SoundDeviceType,
        { { 0, "既定" }, { 1, "WASAPI" }, { 2, "XAudio2" }, { 3, "MME (waveOut)" }, { 4, "ASIO" } }, true));
#endif
    sound.Items.push_back(Bool("Exclusive", "WASAPI を排他モードで使う (遅延が小さくなる)", Config.Exclusive, true));
    sound.Items.push_back(IntChoice("SampleRate", "BufferSize の長さの基準にするサンプリングレート (出力は機器の設定のレートで行う)", Config.SampleRate,
        { { 44100, "44100 Hz" }, { 48000, "48000 Hz" }, { 96000, "96000 Hz" }, { 192000, "192000 Hz" } }, true));
    sound.Items.push_back(Number("BufferSize", "小さいほど低遅延 (途切れる時は大きく)", Config.BufferSize, _ConfigData::MinBufferSize, 8192, 32, 0, true));
    // 24 を下限の追加段階とし、従来の 32 刻みは維持する。
    auto bufferStep = std::move(sound.Items.back().Step);
    sound.Items.back().Step = [this, bufferStep = std::move(bufferStep)](int dir) {
        if (dir > 0 && Config.BufferSize == _ConfigData::MinBufferSize) { Config.BufferSize = 32; }
        else { bufferStep(dir); }
    };
    cats.push_back(std::move(view));

    // ---- オンライン ----
    ConfigCategory online{ "オンライン" };
    online.Items.push_back(Text("ServerAddress", "MultiServer を起動している PC のアドレス", Config.ServerAddress, 255));
    online.Items.push_back(Number("ServerPort", "MultiServer の待ち受けポート", Config.ServerPort, 1, 65535, 1, 0));
#ifndef __ANDROID__
    online.Items.push_back(Bool("DiscordRPC", "Discord にプレイ中の曲を表示し、フレンドに参加ボタンを出す", Config.DiscordRPC));
#endif
    cats.push_back(std::move(online));

#ifndef __ANDROID__
    // ---- 外部ツール ----
    ConfigCategory toolcat{ "動画とツール" };
    // ---- リプレイを動画に書き出す ----
    auto& record = toolcat;
    record.Items.push_back(IntChoice("RecordFps", "リプレイを動画にする時のフレームレート (選曲かリザルトの F9 から書き出す)", Config.RecordFps, { { 30, "30 fps" }, { 60, "60 fps" }, { 120, "120 fps" } }));
    {
        // 保存する形式 (動画・音声のみ)
        ConfigItem it;
        it.Name = "RecordFormat";
        it.Help = "保存する形式 (MP4 / MKV / MOV / WebM / GIF)";
        it.Type = ConfigItemType::Choice;
        it.Get = [this] { return std::string(rec::FindFormat(Config.RecordFormat).Label); };
        it.Step = [this](int dir) {
            const int n = (int)std::size(rec::Formats);
            int index = (int)(&rec::FindFormat(Config.RecordFormat) - rec::Formats);
            index = ((index + (dir > 0 ? 1 : -1)) % n + n) % n;
            Config.RecordFormat = rec::Formats[index].Ext;
        };
        it.Reset = MakeConfigReset(Config.RecordFormat);
        record.Items.push_back(std::move(it));
    }
    record.Items.push_back(Number("RecordCrf", "動画の画質 (小さいほど高画質。libx264 の時)", Config.RecordCrf, 14, 32, 1, 0));
    record.Items.push_back(Text("RecordCodec", "映像のエンコーダ (libx264 / h264_nvenc / h264_qsv / h264_amf)", Config.RecordCodec, 32));
    for (ToolKind kind : { ToolKind::Ffmpeg, ToolKind::YtDlp }) {
        ConfigItem it;
        it.Name = ToolName(kind);
        it.Help = kind == ToolKind::Ffmpeg
            ? "リプレイの動画への書き出し・音源の変換に使う。配布元 (BtbN/FFmpeg-Builds, GPL) からダウンロードして導入・更新する"
            : "SONGURL / MOVIEURL のダウンロードに使う。配布元 (github.com/yt-dlp, Unlicense) からダウンロードして導入・更新する";
        it.Type = ConfigItemType::Action;
        it.Get = [kind] {
            const fs::path path = FindTool(kind);
            if (path.empty()) { return std::string("未導入 (選んで導入)"); }
            std::error_code ec;
            const bool local = fs::equivalent(path.parent_path(), GetExecutablePath(), ec);
            return std::string(local ? "導入済み (選んで更新)" : "PATH にあり (選ぶと導入)");
        };
        it.Step = [this, kind](int) {
            if (ConfirmToolInstall(kind, FindTool(kind).empty() ? "外部ツールを導入します。" : "最新版に更新します。")) {
                InstallTool(kind);
            }
        };
        toolcat.Items.push_back(std::move(it));
    }
    cats.push_back(std::move(toolcat));

    // ---- キー ----
    ConfigCategory keys{ "キー" };
    for (int lane = 0; lane < _ConfigData::KeyLaneCount; ++lane) {
        ConfigItem it;
        it.Name = ConfigLaneKey(lane);
        it.Help = lane < 4 ? "枠を選んでキーかゲームパッドのボタンを押す / 「+」で追加 / Delete・右クリックで外す"
            : "メニューで Esc (戻る・ポーズ) の代わりに使うキー・ボタン。割り当てていない十字キーは ↑↓←→ として働く";
        it.Type = ConfigItemType::Key;
        it.Index = lane;
        it.Keys = Config.KeyLanes(lane);
        if (it.Keys) { it.Reset = MakeConfigReset(*it.Keys); }
        keys.Items.push_back(std::move(it));
    }
    keys.Items.push_back(Number("KeyHoldProcInterval", "メニューでキーを押し続けた時の移動間隔 (秒)", Config.KeyHoldProcInterval, 0.02, 1.0, 0.01, 2));
    cats.push_back(std::move(keys));
#else
    ConfigCategory keys{ "キー" };
    ConfigItem external;
    external.Name = "外部入力の割り当て";
    external.Help = "おうち太鼓・キーボード・ゲームパッドのボタンや軸を各レーンへ割り当てる";
    external.Type = ConfigItemType::Action;
    external.Get = [] { return std::string("キー設定を開く…"); };
    external.Step = [](int) { AndroidConfigureExternalInput(); };
    keys.Items.push_back(std::move(external));
    cats.push_back(std::move(keys));
#endif
    // ---- リセット (右端のカテゴリ): カテゴリごと・すべての設定を既定値に戻す、キャッシュや記録を消す ----
    // 間違えて押さないよう、同じ項目をもう一度押した時だけ実行する
    ConfigCategory reset{ "リセット" };
    const size_t settingcats = cats.size();
    for (size_t ci = 0; ci < settingcats; ++ci) {
        if (std::ranges::none_of(cats[ci].Items, [](const ConfigItem& item) { return (bool)item.Reset; })) { continue; }
        ConfigItem it;
        it.Name = "Reset: " + cats[ci].Name;
        it.Help = "「" + cats[ci].Name + "」の項目をすべて既定値に戻す (1 つだけ戻す時は、その項目を選んで Delete か右クリック)";
        it.Type = ConfigItemType::Action;
        const std::string key = it.Name;
        it.Get = [this, key] { return std::string(ConfigArmed(key) ? "もう一度押すと戻します" : "既定値に戻す…"); };
        it.Step = [this, ci, key](int) {
            if (!ConfigConfirm(key, "もう一度押すと「" + ConfigUI.Categories[ci].Name + "」の項目をすべて既定値に戻します")) { return; }
            const bool restart = ConfigResetCategory(ci);
            ConfigChanged();
            ShowConfigMessage("「" + ConfigUI.Categories[ci].Name + "」の項目を既定値に戻しました" + (restart ? " (* の項目は再起動後に反映されます)" : ""));
        };
        reset.Items.push_back(std::move(it));
    }
    {
        ConfigItem it;
        it.Name = "Reset: すべて";
        it.Help = "すべてのカテゴリの項目を既定値に戻す (譜面フォルダは変えない)";
        it.Type = ConfigItemType::Action;
        const std::string key = it.Name;
        it.Get = [this, key] { return std::string(ConfigArmed(key) ? "もう一度押すと戻します" : "既定値に戻す…"); };
        it.Step = [this, settingcats, key](int) {
            if (!ConfigConfirm(key, "もう一度押すと、すべての項目を既定値に戻します")) { return; }
            bool restart = false;
            for (size_t ci = 0; ci < settingcats && ci < ConfigUI.Categories.size(); ++ci) { restart |= ConfigResetCategory(ci); }
            ConfigChanged();
            ShowConfigMessage(std::string("すべての項目を既定値に戻しました") + (restart ? " (* の項目は再起動後に反映されます)" : ""));
        };
        reset.Items.push_back(std::move(it));
    }
    // キャッシュ・一時ファイル・記録の削除
    struct ClearTarget { const char* Name; const char* Help; const char* Done; std::vector<const char*> Paths; int Kind; };
    const std::vector<ClearTarget> targets = {
        { "Clear: 譜面一覧", "譜面一覧のキャッシュ (chartcache.bin) を消して、譜面フォルダを読み直す", "譜面一覧のキャッシュを消しました (裏で読み直しています)", { "chartcache.bin" }, 1 },
        { "Clear: 一時ファイル", "ダウンロード・オフセット調整・テストプレイの一時ファイル (download / calibration / temp.tja) を消す", "一時ファイルを消しました", { "download", "calibration", "temp.tja" }, 0 },
        { "Clear: 演奏の記録", "すべての譜面のスコアと王冠の記録 (scoredata.json) を消す (元に戻せません)", "演奏の記録を消しました", { "scoredata.json", "scoredata.json.bak", "scoredata.json.broken" }, 2 },
    };
    for (const auto& t : targets) {
        ConfigItem it;
        it.Name = t.Name;
        it.Help = t.Help;
        it.Type = ConfigItemType::Action;
        const std::string key = it.Name;
        it.Get = [this, key] { return std::string(ConfigArmed(key) ? "もう一度押すと消します" : "消す…"); };
        it.Step = [this, key, t](int) {
            if (!ConfigConfirm(key, std::string("もう一度押すと消します: ") + t.Help)) { return; }
            std::error_code ec;
            size_t failed = 0;
            if (t.Kind == 1) { CatalogFinishAll(); }       // 裏で読んでいる途中なら、消したキャッシュを書き戻されないよう先に終わらせる
            for (const char* name : t.Paths) {
                const fs::path path = GetExecutablePath() / name;
                if (!fs::exists(path, ec)) { continue; }
                fs::remove_all(path, ec);
                if (ec) { ++failed; }
            }
            if (t.Kind == 1) { ReloadCharts(); }
            if (t.Kind == 2) { ScoreCache = json::object(); IsScoreCacheLoaded = true; }
            ShowConfigMessage(failed == 0 ? std::string(t.Done) : std::string("消せないファイルがありました (使用中の可能性があります)"));
        };
        reset.Items.push_back(std::move(it));
    }
    cats.push_back(std::move(reset));
}

const char* Game::ConfigLaneKey(int lane) {
    static const char* names[] = { "KaInputLeft", "DonInputLeft", "DonInputRight", "KaInputRight", "BackInput" };
    return lane >= 0 && lane < _ConfigData::KeyLaneCount ? names[lane] : "";
}

const char* Game::ConfigLaneName(int lane) {
    static const char* names[] = { "カッ (左)", "ドン (左)", "ドン (右)", "カッ (右)", "戻る" };
    return lane >= 0 && lane < _ConfigData::KeyLaneCount ? names[lane] : "";
}
