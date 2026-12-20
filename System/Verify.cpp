// 判定の確認: 記録したリプレイを画面に出さずに再生し、記録した時と同じ結果になるかを確かめる。
//   FreedomApopicStyle.exe --check-replays <リプレイと譜面のフォルダ> [--report <結果を書くファイル>]
// 動画の書き出しと同じ仕組み (決まった時刻で 1 フレームずつ進める) で、実時間より速く進む。
// 設定・記録・リプレイには書き込まない。UnitTests/judge.bat から使う。
#include "../Game.hpp"

#ifndef __ANDROID__

void Game::VerifyBegin(const fs::path& folder, const fs::path& report) {
    std::error_code ec;
    Verify.Active = true;
    Verify.Folder = fs::absolute(folder, ec);
    Verify.Report = report.empty() ? fs::temp_directory_path(ec) / "fas-check-replays.txt" : report;
    Verify.Files = replay::Files(Verify.Folder);
    std::ranges::sort(Verify.Files);
    // ふだんの設定を変えずに動かす: 何も書かない・音を出さない・窓を出さない・ダイアログで止まらない
    Config.NoWrite = true;
    Config.FirstRun = false;
    Config.MultiBoot = true;
    Config.FullScreen = false;
    Config.Exclusive = false;
    Config.DiscordRPC = false;
    Config.SkinName = "Default";
    Config.SongVolume = Config.SEVolume = 0;
    Config.WaitVSync = false;
    Config.FastInput = false;
    SetSilentErrors(true);
}

void Game::VerifyFail(const std::string& why) {
    ++Verify.Failed;
    Verify.Lines.push_back("FAIL " + Verify.Name + "\r\n    " + why);
    Verify.Running = false;
}

// リザルトに着いた: 記録した時の結果と比べる
void Game::VerifyResult() {
    const auto& judge = Chart.Judge[0];
    const auto& h = Replay.Source.Info;
    const int crown = Chart.IsDanMode() ? DanCrown() : ResultCrown(judge);
    auto text = [](uint64_t score, uint64_t good, uint64_t ok, uint64_t bad, uint64_t roll, uint64_t combo, int crown) {
        return "スコア " + std::to_string(score) + " / 良 " + std::to_string(good) + " / 可 " + std::to_string(ok) + " / 不可 " + std::to_string(bad)
            + " / 連打 " + std::to_string(roll) + " / 最大コンボ " + std::to_string(combo) + " / 王冠 " + std::to_string(crown);
    };
    const std::string expected = text(h.Score, h.Good, h.Ok, h.Bad, h.Roll, h.MaxCombo, h.Crown);
    const std::string actual = text(judge.Score, judge.Good, judge.Ok, judge.Bad, judge.Roll, judge.MaxCombo, crown);
    if (expected == actual) {
        Verify.Lines.push_back("ok   " + Verify.Name + "  (" + actual + ")");
        Verify.Running = false;
        return;
    }
    VerifyFail("記録: " + expected + "\r\n    今回: " + actual + (Replay.ChartChanged ? "\r\n    (譜面の中身が、記録した時と違います)" : ""));
}

void Game::VerifyFinish() {
    const size_t total = Verify.Files.size();
    std::string out = "\xEF\xBB\xBF";
    for (const auto& line : Verify.Lines) { out += line + "\r\n"; }
    if (total == 0) { out += "リプレイ (.fasreplay) がありません: " + PathToU8(Verify.Folder) + "\r\n"; }
    out += "\r\n" + std::to_string(total) + " replays, " + std::to_string(Verify.Failed) + " failed\r\n";
    std::ofstream file(Verify.Report, std::ios::binary | std::ios::trunc);
    file.write(out.data(), (std::streamsize)out.size());
    file.close();
    Verify.ExitCode = (Verify.Failed > 0 || total == 0 || !file.good()) ? 1 : 0;
    Verify.Running = false;
    Verify.Done = true;
    EndFlag = true;
}

// 何も再生していない時に次のリプレイを始め、全部終わったら結果を書いて終わる
void Game::VerifyTick() {
    if (!Verify.Active || Verify.Done || Recorder.Active) { return; }
    const auto now = std::chrono::steady_clock::now();
    const bool idle = NowScene == Scene::Title && MemScene == Scene::Title && !Fade.PendingScene && !Replay.Pending && !Replay.Playing;
    if (Verify.Running) {
        auto errors = [&] { std::string s; for (const auto& e : TakeSilentErrors()) { s += (s.empty() ? "" : " / ") + e; } std::ranges::replace(s, '\n', ' '); return s; };
        if (idle) { const std::string e = errors(); VerifyFail(e.empty() ? std::string("演奏を始められませんでした") : e); }
        else if (now - Verify.StartedAt > std::chrono::seconds(300)) { VerifyFail("時間切れ (5 分たっても終わりません) " + errors()); VerifyFinish(); }
        return;
    }
    if (!idle || CatalogLoading()) { return; }
    if (Verify.Index >= Verify.Files.size()) { VerifyFinish(); return; }
    const fs::path path = Verify.Files[Verify.Index++];
    Verify.Name = PathToU8(path.filename());
    Verify.Running = true;
    Verify.StartedAt = now;
    TakeSilentErrors();
    Replay.Message.clear();
    ReplayStart(path, true);
    if (!Replay.Pending) { VerifyFail(Replay.Message.empty() ? std::string("リプレイを始められませんでした") : Replay.Message); }
}

// 1 フレーム進める (RecorderStep の代わり): 画面には出さず、動画も作らない
void Game::VerifyStep() {
    using namespace std::chrono;
    gameclock::Set(Recorder.StartedAt + duration_cast<gameclock::Steady::duration>(duration<double>((double)Recorder.Frame / Recorder.Fps)));
    ++Recorder.Frame;
    Proc();
    gfx::Clear();
    Draw();
    gfx::Submit();
    if (!Recorder.Active) { return; }
    auto stop = [&] {
        Recorder.Active = false;
        gameclock::Release();
        if (NowScene == Scene::Playing) {
            Training.Init();
            Dan.Reset();
            Chart.Init(true);
        }
        NowScene = Scene::Title;
    };
    if (NowScene != Scene::Loading && NowScene != Scene::Playing && NowScene != Scene::Result) {
        VerifyFail("演奏が途中で終わりました");
        stop();
    }
    else if (NowScene == Scene::Result && MemScene == Scene::Result) {
        VerifyResult();
        stop();
    }
    else if (steady_clock::now() - Verify.StartedAt > seconds(300)) {
        VerifyFail("時間切れ (5 分たっても終わりません)");
        stop();
        VerifyFinish();
    }
}

#endif
