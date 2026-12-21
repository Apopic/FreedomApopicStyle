#include "../Game.hpp"

fs::path Game::ReplayDirectory() { return GetExecutablePath() / "replays"; }

// ===================================================================== 記録
void Game::ReplayRecordInit() {
    Replay.Next = 0;
    Replay.LastStep = -std::numeric_limits<double>::infinity();
    Replay.LastProc = 0;
    // 段位の 2 曲目以降は 1 曲目から続ける
    if (Dan.Active && Dan.SongIndex > 0) {
        if (Replay.Recording) { Replay.Record.Songs.emplace_back(); }
        return;
    }
    // テストプレイ・トレーニング・オンラインは残さない。
    // オートは打鍵を残さず「オートだった」ことだけを残す (h.Play.AutoPlay。再生する時にオートで演奏し直す)
    Replay.Recording = Config.ReplaySave && !Replay.Playing && !IsMulti && !Editor.Testing && !Calib.Active
        && (!Config.TrainingMode || Chart.IsDanMode());
    Replay.Record = {};
    if (!Replay.Recording) { return; }
    auto& h = Replay.Record.Info;
    h.Chart = FavoriteKey(Chart.OriginalData.ChartPath);
    h.ChartHash = Replay.ChartHash;
    h.Course = (int)CourseIndex;
    h.Seed = Replay.Seed;
    h.Title = Chart.OriginalData.Title;
    h.Subtitle = Chart.OriginalData.Subtitle;
    h.CourseName = CourseLabel((int)CourseIndex);
    h.Play = Config.GetPlayOptions();
    Replay.Record.Songs.emplace_back();
}

void Game::ReplayRecordHit(double now, double at, int lane, bool late) {
    if (!Replay.Recording || Replay.Record.Songs.empty()) { return; }
    Replay.Record.Songs.back().push_back({ std::min(Replay.LastProc, now), now, at, (uint8_t)(lane | (late ? replay::LateFlag : 0)) });
}

void Game::ReplayRecordSave() {
    if (!std::exchange(Replay.Recording, false)) { return; }
    replay::Data data = std::move(Replay.Record);
    Replay.Record = {};
    // 途中でオートを切り替えた演奏は、同じように再生できないので残さない。オートでない時は、1 回も叩いていなければ残さない
    if (data.Info.Play.AutoPlay != Config.AutoPlay || (Chart.AutoUsed && !data.Info.Play.AutoPlay)) { return; }
    if (!data.Info.Play.AutoPlay && std::ranges::all_of(data.Songs, [](const auto& s) { return s.empty(); })) { return; }
    const auto& judge = Chart.Judge[0];
    auto& h = data.Info;
    h.Score = judge.Score; h.Good = judge.Good; h.Ok = judge.Ok; h.Bad = judge.Bad;
    h.Roll = judge.Roll; h.MaxCombo = judge.MaxCombo; h.Accuracy = judge.Accuracy;
    h.Crown = Chart.IsDanMode() ? DanCrown() : ResultCrown(judge);
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char text[32], stamp[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm);
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
    h.Date = text;
    if (!replay::Save(ReplayDirectory() / U8ToPath(std::string(stamp) + replay::Extension), data)) {
        ShowSelectMessage("リプレイを保存できませんでした (replays フォルダに書き込めません)");
        return;
    }
    replay::Prune(ReplayDirectory(), Config.ReplayKeep);
}

// ===================================================================== 再生
void Game::ReplayStart(const fs::path& path, bool exporting) {
    auto data = replay::Load(path);
    if (!data) { Replay.Message = "リプレイを読めません (壊れているか、別の版のファイルです)"; return; }
    std::error_code ec;
    if (Verify.Active) {
        // 判定の確認: リプレイと同じフォルダに置いた譜面を使う
        const fs::path local = Verify.Folder / U8ToPath(data->Info.Chart).filename();
        data->Info.Chart = PathToU8(local);
    }
    if (!fs::is_regular_file(GetExecutablePath() / U8ToPath(data->Info.Chart), ec)) {
        // 譜面を移した時は、同じ中身の譜面を使う
        if (const auto it = ChartKeyByHash.find(data->Info.ChartHash); it != ChartKeyByHash.end()) { data->Info.Chart = it->second; }
    }
    if (!fs::is_regular_file(GetExecutablePath() / U8ToPath(data->Info.Chart), ec)) {
        Replay.Message = "譜面が見つかりません: " + data->Info.Chart;
        return;
    }
#ifndef __ANDROID__
    if (exporting && !Verify.Active && !EnsureTool(ToolKind::Ffmpeg, "動画の書き出しには ffmpeg が必要です。")) {
        Replay.Message = "動画の書き出しには ffmpeg が必要です";
        return;
    }
    if (exporting && Recorder.Muxing) { Replay.Message = "前の動画を仕上げています。終わってからもう一度選んでください"; return; }
#else
    exporting = false;
#endif
    Replay.Pending = std::move(data);
    Replay.PendingExport = exporting;
    Replay.Open = false;
    ResetDemoSong();
    if (NowScene != Scene::Result) { PrevScene = NowScene; }
    NowScene = Scene::Loading;
}

void Game::ReplayBegin() {
    if (!Replay.Pending) { return; }
    ReplayEnd();
    Replay.Source = std::move(*Replay.Pending);
    Replay.Pending.reset();
    Replay.Playing = true;
    Replay.Export = Replay.PendingExport;
    // 直前の演奏で一時的に変えた次郎形式が残っていれば、先に元へ戻す
    if (Config.JiroChartModeSaved) { Config.JiroChartMode = *Config.JiroChartModeSaved; Config.JiroChartModeSaved.reset(); }
    Replay.SavedOptions = Config.GetPlayOptions();
    Replay.SavedCourse = CourseIndex;
    Config.OptionsToWrite = Replay.SavedOptions;
    Config.SetPlayOptions(Replay.Source.Info.Play);
    CourseIndex = (size_t)Replay.Source.Info.Course;
    Training.Init();
    Replay.Speed = 1;
}

void Game::ReplayEnd() {
    if (!Replay.Playing) { return; }
    ReplayStartSaved.reset();
    Replay.Speed = 1;
    Replay.Playing = Replay.Export = Replay.ChartChanged = false;
    Replay.Source = {};
    if (Replay.SavedOptions) { Config.SetPlayOptions(*Replay.SavedOptions); CourseIndex = Replay.SavedCourse; }
    Replay.SavedOptions.reset();
    Config.OptionsToWrite.reset();
}

auto Game::ReplayHits() const -> const std::vector<replay::Hit>* {
    const size_t song = Dan.Active ? Dan.SongIndex : 0;
    return Replay.Playing && song < Replay.Source.Songs.size() ? &Replay.Source.Songs[song] : nullptr;
}

// 記録した打撃を、元と同じ時刻の処理で判定する。打撃のあった処理とその 1 つ前の処理の間では、元の演奏でも何も判定していないので、ここでも進めない
void Game::ReplayProc() {
    const auto frame = std::chrono::steady_clock::now();
    const auto passed = std::min<std::chrono::steady_clock::duration>(frame - std::exchange(Replay.FrameAt, frame), std::chrono::milliseconds(100));
    if (ReplayMoving()) {
        ReplayControlProc();
        if (Replay.Speed > 1) { gameclock::Skip(passed * (Replay.Speed - 1)); }
    }
    ReplayAdvance(ChartNowTime(1000) + Training.Offset);
}

// 演奏が進んでいて、早送りや移動ができる
bool Game::ReplayMoving() const {
    return Replay.Playing && !Exporting() && NowScene == Scene::Playing && !PlayingPause.Active
        && PlayingBlackout.Kind == PlayingBlackoutKind::None && Chart.NowTime.IsRunning();
}

void Game::ReplayAdvance(double now) {
    auto run = [&](double at) {
        Replay.Step = at;
        Replay.LastStep = at;
        PlayingProc();
        Replay.Step.reset();
    };
    auto stopped = [&] { return NowScene != Scene::Playing || PlayingPause.Active || PlayingBlackout.Kind != PlayingBlackoutKind::None || !Chart.NowTime.IsRunning(); };
    if (stopped()) { PlayingProc(); return; }
    const auto* hits = ReplayHits();
    for (bool ran = false;;) {
        if (!hits || Replay.Next >= hits->size() || (*hits)[Replay.Next].Prev > now) { run(now); return; }
        const auto& hit = (*hits)[Replay.Next];
        if (hit.Prev > Replay.LastStep) {
            run(hit.Prev);
            ran = true;
            if (stopped()) { return; }
        }
        if (hit.Proc > now) {
            if (!ran) { run(std::max(Replay.LastStep, hit.Prev)); }     // 時刻は進めず、一時停止などの操作だけ受け付ける
            return;
        }
        const size_t before = Replay.Next;
        run(std::max(hit.Proc, Replay.LastStep));
        ran = true;
        if (stopped() || Replay.Next == before) { return; }
    }
}

// ===================================================================== 早送りと小節の移動
// 判定で変わるもの。曲の頭で写しておき、戻る時に書き戻す (判定で新しい状態を使うようになったら、ここにも足す)
static auto ChartJudgeState(auto& c) {
    return std::tie(c.RawNoteDatas, c.Judge, c.BranchDatas, c.NowBranchFlag, c.NowBranchAnimation, c.BranchAnimationTimer, c.BranchAnimationTime,
        c.RollViewEndTimer, c.WaitRollTime, c.LevelHold, c.NowGoGo, c.AutoPlayLR, c.ScanStart, c.ScanTime,
        c.JiroCursor[0], c.JiroCursor[1], c.JiroCursor[2], c.JiroNext, c.JiroShown, c.JiroAnimating, c.JiroAnimTick, c.JiroUpcomingStart);
}
static auto DanJudgeState(auto& d) {
    return std::tie(d.Exams, d.SongStart, d.SongCombo, d.SongMaxCombo, d.LastCombo, d.Failed);
}
template<class... T> static std::tuple<std::remove_cvref_t<T>...> CopyState(const std::tuple<T&...>& refs) { return refs; }

struct Game::ReplayStartState {
    decltype(CopyState(ChartJudgeState(std::declval<PlayData&>()))) Chart;
    decltype(CopyState(DanJudgeState(std::declval<DanState&>()))) Dan;
    std::vector<float> Errors;
};

void Game::ReplaySeekInit() {
    ReplayStartSaved.reset();
    Replay.Seeking = false;
    Replay.FrameAt = std::chrono::steady_clock::now();
    Replay.Bars.clear();
    if (!Replay.Playing || Exporting()) { return; }
    ReplayStartSaved = std::make_shared<ReplayStartState>(CopyState(ChartJudgeState(Chart)), CopyState(DanJudgeState(Dan)), HitStats.Play);
    for (const auto& note : Chart.RawNoteDatas) {
        if (note.BarlineDisplay && std::isfinite(note.AbsTime) && note.AbsTime >= 0) { Replay.Bars.push_back(note.AbsTime); }
    }
    std::ranges::sort(Replay.Bars);
    // 分岐ごとの同じ小節線や、ギミックで重ねた小節線は 1 つに数える
    const auto same = std::ranges::unique(Replay.Bars, [](double a, double b) { return b - a < 50; });
    Replay.Bars.erase(same.begin(), same.end());
}

size_t Game::ReplayBarAt(double now) const {
    return (size_t)(std::ranges::upper_bound(Replay.Bars, now + 1) - Replay.Bars.begin());
}

void Game::ReplaySongResume() {
    const double pos = ChartNowTime(1000) + Training.Offset - Chart.SongBlankTime;
    if (NowScene == Scene::Playing && !ReplaySilent() && pos > 0 && pos < snd::TotalMs(Chart.SongData.Handle)) { PlaySongFrom(pos); }
}

void Game::ReplaySetSpeed(int speed) {
    speed = std::clamp(speed, 1, 8);
    if (speed == Replay.Speed) { return; }
    Replay.Speed = speed;
    if (speed > 1) { Chart.SongData.Stop(); }
    else { ReplaySongResume(); }
}

void Game::ReplaySeek(double to) {
    if (!ReplayStartSaved || !ReplayMoving()) { return; }
    const double rate = 1000.0 * Chart.SongSpeed;       // 実際の 1 秒で進む譜面の時刻
    // 曲の終わりを越えると、移動の途中でリザルトへ行ってしまう
    const double end = Chart.SongBlankTime + std::max(5000.0, snd::TotalMs(Chart.SongData.Handle));
    to = std::clamp(to, 0.0, std::max(0.0, end - 1));
    auto after = [](gameclock::TimePoint from, double seconds) { return from + std::chrono::duration_cast<gameclock::Steady::duration>(std::chrono::duration<double>(seconds)); };

    Replay.Seeking = true;
    Chart.SongData.Stop();
    gameclock::Set(gameclock::Now());       // 移動の間は時計を自分で進める
    double now = ChartNowTime(1000) + Training.Offset;
    if (to < now) {
        ChartJudgeState(Chart) = ReplayStartSaved->Chart;
        DanJudgeState(Dan) = ReplayStartSaved->Dan;
        HitStats.Play = ReplayStartSaved->Errors;
        HitStats.RecentHits.clear();
        for (auto& notes : HitNote) { notes = {}; }
        for (auto& taiko : MiniTaikoFlash) { taiko.Reset(); }
        SkinVoiceReset();
        Replay.Next = 0;
        Replay.LastStep = -std::numeric_limits<double>::infinity();
        Chart.NowTime.Reset();
        Chart.NowTime.Start();
        now = 0;
    }
    // ふだんの 1 フレームと同じくらいの間隔で進める
    const auto from = gameclock::Now();
    const double start = now, step = rate / 60.0;
    for (int i = 1; now < to && ReplayMoving(); ++i) {
        now = std::min(start + step * i, to);
        gameclock::Set(after(from, (now - start) / rate));
        ReplayAdvance(now);
    }
    gameclock::Release();
    Replay.Seeking = false;
    if (!Chart.Judge.empty()) { SkinVoice.LastCombo = Chart.Judge[0].Combo; }      // 飛ばした分のコンボの声は鳴らさない
    ReplaySongResume();
}

void Game::ReplaySeekBar(int step) {
    const auto& bars = Replay.Bars;
    const double now = ChartNowTime(1000) + Training.Offset;
    if (step == INT_MIN) { ReplaySeek(0); return; }
    if (bars.empty()) { ReplaySeek(step == INT_MAX ? 1e9 : now + 2000.0 * step); return; }
    if (step == INT_MAX) { if (bars.back() > now) { ReplaySeek(bars.back()); } return; }
    const size_t at = ReplayBarAt(now);     // bars[at - 1] が今の小節の頭
    if (step > 0) {
        if (at < bars.size()) { ReplaySeek(bars[at]); }
        return;
    }
    if (at == 0) { ReplaySeek(0); return; }
    // 小節に入ってすぐなら 1 つ前へ、そうでなければ今の小節の頭へ (続けて押すと、どんどん戻る)
    const double length = at < bars.size() ? bars[at] - bars[at - 1] : 2000.0;
    const bool head = now - bars[at - 1] > std::min(1000.0 * Chart.SongSpeed, length * 0.6);
    ReplaySeek(head ? bars[at - 1] : at >= 2 ? bars[at - 2] : 0.0);
}

// 操作のボタン: 最初から・前の小節・遅く・速く・次の小節
auto Game::ReplayControlRect(int button) const -> UIRect {
    const float lh = ConfigLineHeight(), w = lh * 4.6f, h = lh * 1.5f, gap = 6.0f;
    const float left = Skin.Info.Resolution.X * 0.5f - (w * ReplayControls + gap * (ReplayControls - 1)) * 0.5f, top = 8.0f + lh * 1.2f;
    return { left + (w + gap) * button, top, left + (w + gap) * button + w, top + h };
}

bool Game::ReplayControlShown() const {
    if (!ReplayMoving()) { return false; }
#ifdef __ANDROID__
    return true;
#else
    return std::chrono::steady_clock::now() - Replay.PointerAt < std::chrono::seconds(3);
#endif
}

void Game::ReplayControlProc() {
    const PointerState pt = ReadPointer();
    const auto now = std::chrono::steady_clock::now();
    const bool shown = ReplayControlShown();
    if (pt.Moved || pt.LeftPressed) { Replay.PointerAt = now; }
    auto action = [&](int button) {
        switch (button) {
        case 0: ReplaySeekBar(INT_MIN); break;
        case 1: ReplaySeekBar(-1); break;
        case 2: ReplaySetSpeed(Replay.Speed / 2); break;
        case 3: ReplaySetSpeed(Replay.Speed * 2); break;
        case 4: ReplaySeekBar(1); break;
        case 5: ReplaySeekBar(INT_MAX); break;
        }
    };
    if (shown && pt.LeftPressed) {
        for (int b = 0; b < ReplayControls; ++b) {
            if (ReplayControlRect(b).Contains(pt.X, pt.Y)) { action(b); return; }
        }
    }
#ifndef __ANDROID__
    auto& input = Input::GetInstance();
    int pressed = -1;
    const std::tuple<int, int, bool> keys[] = { { VK_HOME, 0, false }, { VK_LEFT, 1, true }, { VK_NEXT, 1, true }, { VK_DOWN, 2, false }, { VK_UP, 3, false },
        { VK_RIGHT, 4, true }, { VK_PRIOR, 4, true }, { VK_END, 5, false } };
    for (const auto& [key, button, hold] : keys) {
        input.HitKeyProcess(key, KeyState::Down, [&] { pressed = button; }, hold ? Config.KeyHoldProcInterval : -1.0);
    }
    if (pressed >= 0) { action(pressed); }
#endif
}

void Game::ReplayControlDraw() {
    if (!ReplayControlShown()) { return; }
    static const char* text[] = { "最初から", "前の小節", "遅く", "速く", "次の小節" };
    for (int b = 0; b < ReplayControls; ++b) {
        const UIRect r = ReplayControlRect(b);
        const bool off = (b == 2 && Replay.Speed <= 1) || (b == 3 && Replay.Speed >= 8);
        UIBox(r, gfx::Rgb(40, 44, 64), off ? 90 : 200);
        UIText(ConfigSmallFont(), (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f, text[b], off ? gfx::Rgb(130, 130, 140) : gfx::Rgb(255, 255, 255), 1);
    }
}

// ===================================================================== 一覧
std::string Game::ReplayButtonText(int button) const {
#ifndef __ANDROID__
    const char* key[] = { " (Enter)", " (E)", " (F)", " (Del)", " (Tab)", " (Esc)" };
#else
    const char* key[] = { "", "", "", "", "", "" };
#endif
    const bool keep = Replay.Selected < (int)Replay.List.size() && Replay.List[Replay.Selected].Info.Keep;
    const char* text[] = { "再生", "動画にする", keep ? "残さない" : "残す", Replay.ConfirmDelete ? "本当に消す" : "消す", Replay.OnlyChart ? "全部の譜面" : "この譜面", "閉じる" };
#ifdef __ANDROID__
    if (button == 1) { return ""; }     // ffmpeg が無いので書き出せない
#endif
    if (button == 4 && Replay.ChartKey.empty()) { return ""; }
    return std::string(text[button]) + key[button];
}

void Game::ReplayPanelOpen(const std::string& chartkey) {
    Skin.Base->SongSelect.SE.Don.Play();
    Replay.ChartKey = chartkey;
    Replay.OnlyChart = !chartkey.empty();
    Replay.Message.clear();
    Replay.Selected = Replay.Top = 0;
    Replay.Open = true;
    ReplayPanelReload();
    if (Replay.List.empty() && Replay.OnlyChart) { Replay.OnlyChart = false; ReplayPanelReload(); }
}

void Game::ReplayPanelReload() {
    Replay.List = replay::List(ReplayDirectory());
    if (Replay.OnlyChart) { std::erase_if(Replay.List, [&](const replay::Entry& e) {
        if (e.Info.Chart == Replay.ChartKey) { return false; }
        const auto it = ChartKeyByHash.find(e.Info.ChartHash);      // 記録した後に譜面を移した
        std::error_code ec;
        return it == ChartKeyByHash.end() || it->second != Replay.ChartKey || fs::exists(GetExecutablePath() / U8ToPath(e.Info.Chart), ec);
        }); }
    Replay.ConfirmDelete = false;
    Replay.Selected = std::clamp(Replay.Selected, 0, std::max(0, (int)Replay.List.size() - 1));
}

void Game::ReplayPanelAction(int button) {
    if (ReplayButtonText(button).empty()) { return; }
    const bool confirm = std::exchange(Replay.ConfirmDelete, false);
    const bool selected = Replay.Selected < (int)Replay.List.size();
    if (button < 4 && !selected) { return; }
    auto& se = Skin.Base->SongSelect.SE;
    (button < 2 ? se.Don : se.Ka).Play();
    Replay.Message.clear();
    switch (button) {
    case 0: case 1:
        ReplayStart(fs::path(Replay.List[Replay.Selected].Path), button == 1);
        break;
    case 2: {
        auto& entry = Replay.List[Replay.Selected];
        auto data = replay::Load(entry.Path);
        if (data) { data->Info.Keep = !data->Info.Keep; }
        if (data && replay::Save(entry.Path, *data)) { entry.Info.Keep = data->Info.Keep; }
        else { Replay.Message = "リプレイを書き換えられませんでした"; }
        break;
    }
    case 3: {
        if (!confirm) { Replay.ConfirmDelete = true; Replay.Message = "消すと元に戻せません。もう一度「消す」を選ぶと消します"; break; }
        std::error_code ec;
        fs::remove(Replay.List[Replay.Selected].Path, ec);
        ReplayPanelReload();
        Replay.Message = ec ? "消せませんでした" : "消しました";
        break;
    }
    case 4: Replay.OnlyChart = !Replay.OnlyChart; Replay.Selected = Replay.Top = 0; ReplayPanelReload(); break;
    case 5: Replay.Open = false; Replay.List.clear(); break;
    }
#ifndef __ANDROID__
    if (!Replay.Open) { Input::GetInstance().ResyncKeys(); }
#endif
}

auto Game::ReplayPanelRect() const -> UIRect { return { 24.0f, 24.0f, Skin.Info.Resolution.X - 24.0f, Skin.Info.Resolution.Y - 24.0f }; }

auto Game::ReplayRowRect(int row) const -> UIRect {
    const UIRect p = ReplayPanelRect();
    const float lh = ConfigLineHeight(), h = lh * 2.5f, top = p.T + lh * 2.4f + h * row;
    return { p.L + 16.0f, top, p.R - 16.0f, top + h - 6.0f };
}

int Game::ReplayRows() const {
    const float space = ReplayPanelButton(0).T - ConfigLineHeight() * 1.3f - ReplayRowRect(0).T;
    return std::max(1, (int)(space / (ConfigLineHeight() * 2.5f)));
}

auto Game::ReplayPanelButton(int button) const -> UIRect {
    const UIRect p = ReplayPanelRect();
    int count = ReplayButtons;
#ifdef __ANDROID__
    if (button == 1) { return {}; }     // 「動画にする」は無いので詰める
    --count;
    if (button > 1) { --button; }
#endif
    const float w = (p.R - p.L - 24.0f) / count, h = ConfigLineHeight() * 1.9f;
    return { p.L + 16.0f + w * button, p.B - 12.0f - h, p.L + 8.0f + w * (button + 1), p.B - 12.0f };
}

void Game::ReplayPanelProc() {
    const PointerState pt = ReadPointer();
    const int count = (int)Replay.List.size(), rows = ReplayRows();
    auto select = [&](int index) {
        index = std::clamp(index, 0, std::max(0, count - 1));
        if (index == Replay.Selected) { return; }
        Replay.Selected = index;
        Replay.ConfirmDelete = false;
        Replay.Message.clear();
        Skin.Base->SongSelect.SE.Ka.Play();
        if (index < Replay.Top) { Replay.Top = index; }
        if (index >= Replay.Top + rows) { Replay.Top = index - rows + 1; }
    };
    if (pt.Wheel != 0) { Replay.Top -= pt.Wheel; }
    Replay.Top = std::clamp(Replay.Top, 0, std::max(0, count - rows));
    if (pt.LeftPressed) {
        for (int b = 0; b < ReplayButtons; ++b) {
            if (ReplayPanelButton(b).Contains(pt.X, pt.Y)) { ReplayPanelAction(b); return; }
        }
        for (int r = 0; r < rows && Replay.Top + r < count; ++r) {
            if (!ReplayRowRect(r).Contains(pt.X, pt.Y)) { continue; }
            if (Replay.Top + r == Replay.Selected) { ReplayPanelAction(0); }
            else { select(Replay.Top + r); }
            return;
        }
    }
#ifndef __ANDROID__
    auto& input = Input::GetInstance();
    input.HitKeyProcess(VK_UP, KeyState::Down, [&] { select(Replay.Selected - 1); }, Config.KeyHoldProcInterval);
    input.HitKeyProcess(VK_DOWN, KeyState::Down, [&] { select(Replay.Selected + 1); }, Config.KeyHoldProcInterval);
    input.HitKeyProcess(VK_PRIOR, KeyState::Down, [&] { select(Replay.Selected - rows); }, Config.KeyHoldProcInterval);
    input.HitKeyProcess(VK_NEXT, KeyState::Down, [&] { select(Replay.Selected + rows); }, Config.KeyHoldProcInterval);
    const std::pair<int, int> keys[] = { { VK_RETURN, 0 }, { 'E', 1 }, { 'F', 2 }, { VK_DELETE, 3 }, { VK_TAB, 4 }, { VK_ESCAPE, 5 }, { VK_F9, 5 } };
    for (const auto& [key, button] : keys) {
        bool hit = false;
        input.HitKeyProcess(key, KeyState::Down, [&] { hit = true; });
        if (hit) { ReplayPanelAction(button); return; }
    }
#endif
}

void Game::ReplayPanelDraw() {
    const FontData& font = ConfigSmallFont();
    const unsigned int white = gfx::Rgb(255, 255, 255), gray = gfx::Rgb(165, 168, 180), gold = gfx::Rgb(255, 200, 40);
    const float lh = ConfigLineHeight();
    const UIRect p = ReplayPanelRect();
    UIBox({ 0, 0, (float)Skin.Info.Resolution.X, (float)Skin.Info.Resolution.Y }, gfx::Rgb(0, 0, 0), 150);
    UIBox(p, gfx::Rgb(18, 20, 32), 245);
    UIBox(p, gold, 255, false);
    UIText(font, p.L + 20, p.T + lh * 1.2f, std::string("リプレイ (") + (Replay.OnlyChart ? "この譜面" : "全部の譜面") + ")", white);
    UIText(font, p.R - 20, p.T + lh * 1.2f, std::to_string(Replay.List.size()) + " 件", gray, 2);

    const int count = (int)Replay.List.size(), rows = ReplayRows();
    if (count == 0) { UIText(font, (p.L + p.R) * 0.5f, (p.T + p.B) * 0.5f, "リプレイはまだありません (最後まで演奏すると残ります)", gray, 1); }
    for (int r = 0; r < rows && Replay.Top + r < count; ++r) {
        const auto& h = Replay.List[Replay.Top + r].Info;
        const bool selected = Replay.Top + r == Replay.Selected;
        const UIRect row = ReplayRowRect(r);
        UIBox(row, selected ? gfx::Rgb(64, 70, 104) : gfx::Rgb(32, 35, 52), 235);
        if (selected) { UIBox(row, gold, 255, false); }
        const float y1 = row.T + (row.B - row.T) * 0.28f, y2 = row.T + (row.B - row.T) * 0.74f;
        const std::string score = std::to_string(h.Score);
        const float right = ConfigTextWidth(score.c_str()) + 24.0f;
        const std::string name = std::string(h.Keep ? "[残す] " : "") + h.Title + " [" + h.CourseName + "]";
        UIText(font, row.L + 12, y1, FitText(name, font.Handle, row.R - row.L - 24 - right, false), white);
        UIText(font, row.R - 12, y1, score, gold, 2);
        static const char* crowns[] = { "", "クリア", "合格", "フルコンボ", "全良" };
        static const char* dan[] = { "不合格", "", "合格", "金合格" };
        std::string detail = h.Date + "  " + h.Play.PlayerName + "  良 " + std::to_string(h.Good) + " 可 " + std::to_string(h.Ok) + " 不可 " + std::to_string(h.Bad)
            + " 連打 " + std::to_string(h.Roll) + "  精度 " + FormatNumber(h.Accuracy, 2) + "%";
        const char* crown = h.Course == (int)CourseType::Dan ? (h.Crown >= 0 && h.Crown < 4 ? dan[h.Crown] : "") : (h.Crown >= 0 && h.Crown < 5 ? crowns[h.Crown] : "");
        if (*crown) { detail += std::string("  ") + crown; }
        if (h.Play.SongSpeed != 1.0) { detail += "  速さ " + FormatNumber(h.Play.SongSpeed, 2) + " 倍"; }
        if (h.Play.AutoPlay) { detail += "  オート"; }
        UIText(font, row.L + 12, y2, FitText(detail, font.Handle, row.R - row.L - 24, false), gray);
    }
    if (count > rows) {
        const float top = ReplayRowRect(0).T, bottom = ReplayRowRect(rows - 1).B, h = std::max(16.0f, (bottom - top) * rows / count);
        const float y = top + (bottom - top - h) * Replay.Top / std::max(1, count - rows);
        UIBox({ p.R - 12.0f, y, p.R - 7.0f, y + h }, gray, 230);
    }
    const float my = ReplayPanelButton(0).T - lh * 0.65f;
    if (!Replay.Message.empty()) { UIText(font, p.L + 20, my, FitText(Replay.Message, font.Handle, p.R - p.L - 40, false), gfx::Rgb(255, 220, 90)); }
    for (int b = 0; b < ReplayButtons; ++b) {
        const std::string text = ReplayButtonText(b);
        if (text.empty()) { continue; }
        const UIRect r = ReplayPanelButton(b);
        UIBox(r, b == 0 ? gfx::Rgb(214, 116, 20) : b == 3 && Replay.ConfirmDelete ? gfx::Rgb(180, 40, 40) : gfx::Rgb(60, 64, 84), b < 4 && count == 0 ? 90 : 240);
        UIText(font, (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f, FitText(text, font.Handle, r.R - r.L - 8, false), white, 1);
    }
}

bool Game::ReplayOpenButtonShown() const {
    if (IsMulti || Replay.Open || Exporting()) { return false; }
#ifdef __ANDROID__
    if ((NowScene == Scene::SongSelect && !IsCourseSelect) || NowScene == Scene::DanSelect) { return !FilterUI.Open; }
#endif
    return NowScene == Scene::Result;
}

const GraphData& Game::ReplayOpenImage() const {
    return NowScene == Scene::Result ? Skin.Base->Result.Image.Replay : NowScene == Scene::DanSelect ? Skin.Base->DanSelect.Image.Replay : Skin.Base->SongSelect.Image.Replay;
}

auto Game::ReplayOpenButton() const -> UIRect {
    const auto& image = ReplayOpenImage();
    const float w = image.Size.Width * 0.5f, h = image.Size.Height * 0.5f;
    return { image.Pos.X - w, image.Pos.Y - h, image.Pos.X + w, image.Pos.Y + h };
}

std::string Game::ReplaySelectedChart() const {
    if (BoxDatas.empty() || BoxDatas[BoxDataIndex]->IsGenre()) { return ""; }
    return FavoriteKey(BoxDatas[BoxDataIndex]->GetChart()->ChartPath);
}

void Game::ReplayDraw() {
    if (Exporting()) { return; }        // 動画には入れない
    const FontData& font = ConfigSmallFont();
    if (ReplayOpenButtonShown()) {
        ReplayOpenImage().Draw({});
#ifndef __ANDROID__
        const UIRect r = ReplayOpenButton();
        UIText(font, r.L - 8.0f, (r.T + r.B) * 0.5f, "F9", gfx::Rgb(225, 225, 225), 2);
#endif
    }
    if (Replay.Playing && (NowScene == Scene::Playing || NowScene == Scene::Result)) {
        std::string text = "リプレイ";
        const auto& h = Replay.Source.Info;
        if (Replay.ChartChanged) { text += " (記録した時から譜面が変わっています)"; }
        else if (NowScene == Scene::Result && !Chart.Judge.empty() && (Chart.Judge[0].Score != h.Score || Chart.Judge[0].Good != h.Good || Chart.Judge[0].Ok != h.Ok || Chart.Judge[0].Bad != h.Bad)) {
            text += " (記録した時の結果と違います: スコア " + std::to_string(h.Score) + ")";
        }
        if (NowScene == Scene::Playing) {
            if (!Replay.Bars.empty()) { text += "  " + std::to_string(ReplayBarAt(ChartNowTime(1000) + Training.Offset)) + " / " + std::to_string(Replay.Bars.size()) + " 小節"; }
            if (Replay.Speed > 1) { text += "  " + std::to_string(Replay.Speed) + " 倍"; }
        }
        const float w = ConfigTextWidth(text.c_str()) + 24.0f, lh = ConfigLineHeight();
        const float cx = Skin.Info.Resolution.X * 0.5f;
        UIBox({ cx - w * 0.5f, 4.0f, cx + w * 0.5f, 4.0f + lh * 1.2f }, gfx::Rgb(0, 0, 0), 150);
        UIText(font, cx, 4.0f + lh * 0.6f, text, gfx::Rgb(255, 220, 90), 1);
        ReplayControlDraw();
    }
    if (Replay.Open) { ReplayPanelDraw(); }
}
