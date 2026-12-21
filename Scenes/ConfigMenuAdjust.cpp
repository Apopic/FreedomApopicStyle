// 設定: オフセットの自動調整と、おすすめ設定のパネル
#include "../Game.hpp"

bool Game::WriteCalibrationWav(const fs::path& path) {
    constexpr int rate = 48000;
    const double beatms = 500.0;
    const int beats = CalibMeasures * 4;
    const size_t frames = (size_t)((beats * beatms / 1000.0 + 2.0) * rate);
    std::vector<int16_t> pcm(frames * 2, 0);
    for (int b = 0; b < beats; ++b) {
        const size_t start = (size_t)(b * beatms / 1000.0 * rate);
        const double freq = b % 4 == 0 ? 1600.0 : 1000.0;      // 小節の頭は高い音
        for (size_t i = 0; i < (size_t)(0.04 * rate) && start + i < frames; ++i) {
            const double t = (double)i / rate;
            const double v = std::sin(2.0 * 3.14159265358979 * freq * t) * std::exp(-t * 90.0) * 0.8;
            pcm[(start + i) * 2] = pcm[(start + i) * 2 + 1] = (int16_t)(v * 32767.0);
        }
    }
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.write((const char*)&v, 4); };
    auto u16 = [&](uint16_t v) { out.write((const char*)&v, 2); };
    const uint32_t bytes = (uint32_t)(pcm.size() * 2);
    out.write("RIFF", 4); u32(36 + bytes); out.write("WAVE", 4);
    out.write("fmt ", 4); u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
    out.write("data", 4); u32(bytes);
    out.write((const char*)pcm.data(), bytes);
    return (bool)out;
}

void Game::AutoAdjustOffset() {
    std::error_code ec;
    const fs::path dir = GetExecutablePath() / "calibration";
    fs::create_directories(dir, ec);
    if (!WriteCalibrationWav(dir / "click.wav")) { ShowConfigMessage("テスト用の音を作れませんでした"); return; }
    std::string tja = "TITLE:オフセット調整\r\nSUBTITLE:--クリック音に合わせて叩いてください\r\nBPM:120\r\nWAVE:click.wav\r\nOFFSET:0\r\nCOURSE:Oni\r\nLEVEL:1\r\n#START\r\n0,\r\n0,\r\n";
    for (int m = 2; m < CalibMeasures; ++m) { tja += "1111,\r\n"; }
    tja += "#END\r\n";
    Calib = CalibrationState{};
    Calib.Active = true;
    Calib.ConfigPrev = PrevScene;
    Calib.SavedAutoPlay = Config.AutoPlay;
    Calib.SavedTraining = Config.TrainingMode;
    Config.AutoPlay = false;
    Config.TrainingMode = false;
    Editor.Testing = true;
    Editor.Path = dir / "calibration.tja";
    Editor.TestText = tja;
    Editor.TestMeasure = 0;
    CourseIndex = (size_t)CourseType::Oni;
    Training.Init();
    Skin.Base->Title.SE.Don.Play();
    PrevScene = Scene::ConfigMenu;
    NowScene = Scene::Loading;
}

void Game::FinishCalibration() {
    if (!Calib.Active) { return; }
    Calib.Active = false;
    Editor.Testing = false;
    Editor.TestText.clear();
    Config.AutoPlay = Calib.SavedAutoPlay;
    Config.TrainingMode = Calib.SavedTraining;
    Training.Init();
    Chart.Init(true);
    PrevScene = Calib.ConfigPrev;
    if (!Calib.Finished) { ShowConfigMessage("オフセット調整をやめました"); return; }
    if (Calib.Result.Count < 12) { ShowConfigMessage("叩いた数が少ないため、判定オフセットを変えませんでした (" + std::to_string(Calib.Result.Count) + " 回)"); return; }
    const double before = Config.JudgeOffset;
    AddPersonalOffsetSample(before + Calib.Result.Mean, Calib.Result.Count);
    Config.JudgeOffset = std::clamp(std::round(before + Calib.Result.Mean), -500.0, 500.0);
    ConfigChanged();
    Calib.LastResult = "判定 " + FormatSigned(before, 0) + " → " + FormatSigned(Config.JudgeOffset, 0) + "ms";
    // 調整で変わるのは判定オフセットだけ。ほかのオフセットも並べて、今の値が分かるようにする
    ShowConfigMessage("JudgeOffset " + FormatSigned(before, 0) + " → " + FormatSigned(Config.JudgeOffset, 0) + "ms  SongOffset " + FormatSigned(Config.SongOffset, 0)
        + "ms  ChartOffset " + FormatSigned(Config.ChartOffset, 0) + "ms (平均 " + FormatSigned(Calib.Result.Mean, 1) + "ms ±" + FormatNumber(Calib.Result.StdDev, 1)
        + "ms・" + std::to_string(Calib.Result.Count) + " 回)", 15);
}

void Game::OpenRecommendPanel() {
    ConfigUI.Recommend = BuildRecommendations();
    if (ConfigUI.Recommend.empty()) {
        ShowConfigMessage("すでにこの端末へのおすすめの設定になっています");
        return;
    }
    ConfigUI.RecommendOpen = true;
    PointerPrev.Left = true;
}

auto Game::RecommendPanelRect() const -> UIRect {
    const float x = (float)Skin.Info.Resolution.X, y = (float)Skin.Info.Resolution.Y;
    return { x * 0.15f, y * 0.12f, x * 0.85f, y * 0.88f };
}

auto Game::RecommendButtonRect(int index) const -> UIRect {
    const UIRect r = RecommendPanelRect();
    const float w = std::min(200.0f, (r.R-r.L-60.0f)*0.5f);
    const float cx = (r.L + r.R) * 0.5f + (index == 0 ? -w * 0.5f - 12.0f : w * 0.5f + 12.0f);
    return { cx - w * 0.5f, r.B - 66.0f, cx + w * 0.5f, r.B - 18.0f };
}

void Game::ConfigRecommendProc(const PointerState& pt) {
    auto Apply = [&] {
        bool restart = false;
        for (auto& change : ConfigUI.Recommend) {
            change.Apply();
            restart = restart || change.Restart;
        }
        Config.Write();
        gfx::SetVSync(Config.WaitVSync);
        Skin.Base->Title.SE.Don.Play();
        ShowConfigMessage(std::to_string(ConfigUI.Recommend.size()) + " 項目を変更しました" + (restart ? " (* の項目は再起動後に反映されます)" : ""));
        ConfigUI.RecommendOpen = false;
        ConfigUI.Recommend.clear();
    };
    auto Cancel = [&] {
        Skin.Base->Title.SE.Ka.Play();
        ConfigUI.RecommendOpen = false;
        ConfigUI.Recommend.clear();
    };
    if (pt.LeftPressed && RecommendButtonRect(0).Contains(pt.X, pt.Y)) { Apply(); return; }
    if (pt.LeftPressed && RecommendButtonRect(1).Contains(pt.X, pt.Y)) { Cancel(); return; }
#ifndef __ANDROID__
    Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, Apply);
    if (!ConfigUI.RecommendOpen) { return; }
    Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, Cancel);
#else
    Touch.Process(TouchType::Other, Cancel, Skin.Base->ConfigMenu.Image.Back);
#endif
}

void Game::DrawRecommendPanel(const FontData& font) {
    const unsigned int white = gfx::Rgb(255, 255, 255), black = gfx::Rgb(0, 0, 0), accent = gfx::Rgb(255, 200, 40);
    const UIRect r = RecommendPanelRect();
    UIBox({ 0, 0, (float)Skin.Info.Resolution.X, (float)Skin.Info.Resolution.Y }, black, 130);
    UIBox(r, gfx::Rgb(18, 20, 32), 240);
    UIBox(r, white, 200, false);
    const float lh = ConfigLineHeight();
    float y = r.T + 20.0f + lh * 0.5f;
    UIText(font, r.L + 24, y, FitText("この端末へのおすすめ設定 (次の項目を変更します)",font.Handle,r.R-r.L-48,false), white);
    y += lh * 1.4f;
    const float limit = r.B - 90.0f;
    for (const auto& change : ConfigUI.Recommend) {
        if (y > limit) { UIText(font, r.L + 40, y, "…", white); break; }
        UIText(font, r.L + 40, y, FitText(change.Name + (change.Restart ? " *" : "") + ":  " + change.Before + "  →  " + change.After, font.Handle, r.R - r.L - 64, false), white);
        y += lh;
    }
#ifdef __ANDROID__
    const char* labels[] = { "適用", "キャンセル" };
#else
    const char* labels[] = { "適用 (Enter)", "キャンセル (Esc)" };
#endif
    for (int i = 0; i < 2; ++i) {
        const UIRect b = RecommendButtonRect(i);
        UIBox(b, i == 0 ? gfx::Rgb(214, 116, 20) : gfx::Rgb(50, 54, 70), 230);
        UIBox(b, white, 160, false);
        UIText(font, (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, labels[i], white, 1);
    }
}
