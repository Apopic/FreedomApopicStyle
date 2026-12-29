// 台本どおりに動かす: 選曲・演奏・記録・リプレイ・読み直しを、人の操作なしで確かめる。
//   FreedomApopicStyle.exe --script <台本> [--report <結果を書くファイル>]
// 窓は出さず、音も出さない。設定ファイルには書かないが、記録とリプレイはふだんどおり書く (確かめるため)。
// なので、ゲームを一時フォルダに写して動かすこと (UnitTests/play.bat がそうする)。
// 台本は 1 行に 1 つの命令。# で始まる行と空行は飛ばす。待つ命令は 60 秒で時間切れ (NG) になり、そこで終わる
//   wait <場面>            その場面になるまで待つ (Title / ModeSelect / SongSelect / DanSelect / Playing / Result / ConfigMenu …)
//   goto <場面>            その場面へ移る
//   key <キー>             キーを押して離す (Enter / Esc / Left / Right / Up / Down / Space / F1～F12 / 0x41 など)
//   sleep <秒>             待つ
//   loaded                 曲の一覧を読み終わるまで待つ
//   select <タイトル>       一覧からその譜面を選ぶ (ジャンルは全部開く)
//   course <番号>          コース (0 かんたん ～ 3 おに)
//   play                   選んだ譜面の演奏を始める
//   hit on|off             演奏中、人が叩いたように打鍵する (少しずれる・たまに外す。種は固定)
//   auto on|off            オートプレイ
//   jiro on|off            次郎形式
//   stall <ミリ秒>         画面をその時間だけ止める (PC が重くて止まった時と同じ)
//   seek <ミリ秒>          リプレイの再生をその時刻へ移動する
//   copy <元> <先>         ファイルを写す (元は台本のフォルダから、先はゲームのフォルダから)
//   answer yes|no|cancel   取り込みで同じ名前があった時の答え (上書き・残す・やめる)
//   playing <ミリ秒>        演奏がその時刻を過ぎるまで待つ
//   dan <番号>             段位道場のその曲 (0 から) を演奏し始めるまで待つ
//   reload                 曲の一覧を読み直す (画面を止めずに)
//   write <パス> <タイトル>  小さな譜面を書く (パスはゲームのフォルダから。UTF-8)
//   replay <譜面のキー>     その譜面のいちばん新しいリプレイを再生する
//   import <ファイル> <フォルダ>  ファイル・フォルダ・zip をそのフォルダへ取り込む (落とした時と同じ。ファイルは台本のフォルダから、フォルダはゲームのフォルダから)
//   imported               取り込みが終わるまで待つ
//   expect song                     演奏中の曲の音源を読めている
//   expect charts <数>              一覧にある譜面の数
//   expect best <譜面のキー> <コース> その譜面の記録がある (スコアが 0 より大きい)
//   expect replays <譜面のキー> <数>  その譜面のリプレイの数
//   expect message <文字>            選曲画面のお知らせにその文字が入っている
//   expect noproblem                 お知らせ (ReportProblem) が出ていない
//   expect file|nofile <パス>        そのファイルがある・ない (ゲームのフォルダから)
//   expect bad <数>                  直前の演奏の不可の数
//   expect good <数>                 直前の演奏の良の数
//   expect same                      リプレイの結果が、記録した時と同じ
//   expect time <から> <まで>        今の譜面の時刻 (ミリ秒)
//   expect sounding on|off           曲が鳴っている (鳴っていれば、譜面とのずれが 60ms 未満)
//   expect content <パス> <文字>     そのファイルに文字が入っている
//   expect auto on|off               オートプレイの設定
//   expect notes <数>                譜面制作で開いているコースの音符の数
//   expect cursor <小節> <位置>      譜面制作のカーソル
//   room host               部屋コードの部屋を作る (Epic につなぐ。UnitTests/play-room.ps1 から使う)
//   room join <コード>      部屋コードで参加する
//   room write|read         部屋コードを、結果と同じフォルダの room-code.txt に書く・そこから読んで参加する
//   room wait               room-code.txt ができるまで待つ (相手がログインした後に newid を使うため)
//   room members <人数>     待機室がその人数になるまで待つ
//   room ready              全員が曲を読み終わり、始められるようになるまで待つ
//   room failed <文字>      つながらず、理由にその文字が入る
//   room newid|relay        別の利用者としてつなぐ (同じ PC で 2 人分を試す時)・必ず中継を通す
//   expect lanes <数>       演奏しているレーンの数
//   log <見出し>            今の状態を結果に書く
//   click <x> <y> [right]  その位置をクリックする (スキンの解像度の座標)
//   editor <パス>           譜面制作でその譜面を開く (パスはゲームのフォルダから)
//   note <小節> <位置> [right]  譜面制作で、その小節のその位置 (グリッドの何番目か) をクリックする
//   tap <小節>:<位置> … [right]  本物のマウスと同じ通知で、押してすぐ離す。並べた分を一度に送る (1 フレームの間に何回もクリックした時)
//   press <キー> …         押してすぐ離す。並べた分を一度に送る。Ctrl+V のように組み合わせると、Ctrl を先に離す
//   button <絵の名前> [音符]  譜面制作のボタンをクリックする (Undo / Redo / Play / Stop / Note 1 など。EditorIcon の名前)
//   mouse messages|direct  クリックの送り方 (messages: ウィンドウの通知として送る。本物のマウスと同じ道を通る / direct: 押した状態を直接作る。既定)
//   fps <見出し>            前の fps からの 1 秒あたりのフレーム数を結果に書く
//   shot <ファイル>         今の画面を BMP で残す (結果のファイルと同じフォルダ。先に framerate を使う)
//   vsync on|off            垂直同期と高速入力 (ふだんの設定と同じ道)
//   framerate <数>          フレームの上限 (0 なら上限なし)。垂直同期と高速入力は切る (測る時に)
//   repeat <回数> … end     間の行をその回数くり返す (台本を読む時に展開する)
#include "../Game.hpp"
#include <sstream>

#ifndef __ANDROID__
#include <psapi.h>

namespace {
    using SteadyClock = std::chrono::steady_clock;

    std::optional<Game::Scene> SceneByName(std::string_view name) {
        for (int i = 0; i < (int)Game::Scene::Count; ++i) {
            if (magic_enum::enum_name((Game::Scene)i) == name) { return (Game::Scene)i; }
        }
        return std::nullopt;
    }

    int KeyByName(std::string_view name) {
        static constexpr std::pair<std::string_view, int> keys[] = {
            { "Enter", VK_RETURN }, { "Esc", VK_ESCAPE }, { "Left", VK_LEFT }, { "Right", VK_RIGHT }, { "Up", VK_UP }, { "Down", VK_DOWN },
            { "Space", VK_SPACE }, { "Tab", VK_TAB }, { "Back", VK_BACK }, { "PageUp", VK_PRIOR }, { "PageDown", VK_NEXT },
            { "Home", VK_HOME }, { "End", VK_END }, { "Ctrl", VK_CONTROL }, { "Shift", VK_SHIFT }, { "Delete", VK_DELETE },
        };
        for (const auto& [n, vk] : keys) { if (n == name) { return vk; } }
        if (name.size() >= 2 && name[0] == 'F' && std::isdigit((unsigned char)name[1])) {
            const int n = svtov<int>(name.substr(1));
            if (n >= 1 && n <= 12) { return VK_F1 + n - 1; }
        }
        if (name.starts_with("0x")) { return (int)std::strtol(std::string(name.substr(2)).c_str(), nullptr, 16); }
        if (name.size() == 1 && std::isalnum((unsigned char)name[0])) { return std::toupper((unsigned char)name[0]); }
        return 0;
    }
}

void Game::ScriptBegin(const fs::path& file, const fs::path& report) {
    std::error_code ec;
    Script.Active = true;
    Script.File = fs::absolute(file, ec);
    Script.Report = report.empty() ? GetExecutablePath() / "script-report.txt" : report;
    if (std::ifstream in(Script.File, std::ios::binary); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (line.starts_with("\xEF\xBB\xBF")) { line.erase(0, 3); }
            if (!line.empty() && line.back() == '\r') { line.pop_back(); }
            const std::string_view trimmed = strtrim(line);
            if (trimmed.empty() || trimmed.front() == '#') { continue; }
            Script.Lines.emplace_back(trimmed);
        }
        // repeat <回数> … end を展開する (入れ子もできる)
        std::function<std::vector<std::string>(size_t&, bool)> expand = [&](size_t& i, bool inner) {
            std::vector<std::string> out;
            while (i < Script.Lines.size()) {
                const std::string line = Script.Lines[i++];
                if (line == "end" && inner) { return out; }
                if (line.starts_with("repeat ")) {
                    const int count = std::clamp(svtov<int>(std::string_view(line).substr(7)), 0, 100000);
                    const auto body = expand(i, true);
                    for (int n = 0; n < count; ++n) { out.insert(out.end(), body.begin(), body.end()); }
                    continue;
                }
                out.push_back(line);
            }
            return out;
        };
        size_t first = 0;
        Script.Lines = expand(first, false);
    }
    else {
        Script.Log.push_back("NG   台本を開けません: " + PathToU8(Script.File));
        ++Script.Failed;
    }
    // ふだんの設定を変えずに動かす: 設定は書かない・音を出さない・窓を出さない・ダイアログで止まらない
    Config.NoWrite = true;
    Config.FirstRun = false;
    Config.MultiBoot = true;
    Config.FullScreen = false;
    Config.Exclusive = false;
    Config.DiscordRPC = false;
    Config.SongVolume = Config.SEVolume = 0;
    Config.AutoPlay = false;
    SetSilentErrors(true);
}

void Game::ScriptFinish() {
    std::string out = "\xEF\xBB\xBF";
    for (const auto& line : Script.Log) { out += line + "\r\n"; }
    const bool unfinished = Script.At < Script.Lines.size();
    out += "\r\n" + std::to_string(Script.Checks) + " checks, " + std::to_string(Script.Failed) + " failed"
        + (unfinished ? " (" + std::to_string(Script.Lines.size() - Script.At) + " 行を残して止まりました)" : std::string()) + "\r\n";
    std::ofstream file(Script.Report, std::ios::binary | std::ios::trunc);
    file.write(out.data(), (std::streamsize)out.size());
    file.close();
    Script.ExitCode = (Script.Failed > 0 || unfinished || !file.good()) ? 1 : 0;
    Script.Done = true;
    EndFlag = true;
}

// 演奏中の打鍵: 予定の時刻になったキーを 1 回の Proc だけ押す (ウィンドウのキー入力と同じ道を通る)
void Game::ScriptKeys() {
    const auto now = SteadyClock::now();
    for (size_t i = 0; i < Script.KeyUps.size();) {
        if (now >= Script.KeyUps[i].first) { PostMessageW((HWND)sys::NativeWindow(), WM_KEYUP, (WPARAM)Script.KeyUps[i].second, 1); Script.KeyUps.erase(Script.KeyUps.begin() + (ptrdiff_t)i); }
        else { ++i; }
    }
    if (!Script.Hit) { return; }
    std::vector<int> released;
    for (const int key : Script.Pressed) { __gotkeyboardinput[key] = 0; released.push_back(key); }
    Script.Pressed.clear();
    if (NowScene != Scene::Playing || MemScene != Scene::Playing || !Chart.NowTime.IsRunning() || Replay.Playing) {
        if (NowScene != Scene::Playing) { Script.PlannedSong = SIZE_MAX; }
        return;
    }
    const size_t song = Dan.Active ? Dan.SongIndex : 0;
    auto next = [&] { Script.Random = Script.Random * 1103515245u + 12345u; return (Script.Random >> 8) & 0xFFFF; };
    auto between = [&](double a, double b) { return a + (b - a) * next() / 65535.0; };
    if (Script.PlannedSong != song) {
        Script.PlannedSong = song;
        Script.Plans.clear();
        Script.Next = 0;
        auto first = [](const std::vector<int>& keys) { return keys.empty() ? 0 : keys.front(); };
        const int don[2] = { first(Config.DonInputLeft), first(Config.DonInputRight) };
        const int ka[2] = { first(Config.KaInputLeft), first(Config.KaInputRight) };
        for (const auto& n : Chart.RawNoteDatas) {
            if (n.IsBranch != BranchType::Null && next() % 3 == 0) { continue; }
            if (n.NoteType >= '1' && n.NoteType <= '4') {
                if (next() % 12 == 0) { continue; }         // たまに叩かない
                const double at = n.AbsTime + (next() % 6 == 0 ? between(-115, 115) : between(-30, 30));
                const bool isKa = (n.NoteType - '1') % 2 == 1;
                const int side = (int)(next() % 2);
                Script.Plans.push_back({ at, isKa ? ka[side] : don[side] });
                if (n.NoteType >= '3' && next() % 4) { Script.Plans.push_back({ at + between(0, 40), isKa ? ka[1 - side] : don[1 - side] }); }   // 大音符は両手
            }
            if (n.NoteType >= '5' && n.NoteType <= '7') {
                for (double at = n.AbsTime + between(-20, 20); at < n.RollEndTime + 30; at += between(45, 90)) { Script.Plans.push_back({ at, don[next() % 2] }); }
            }
        }
        std::erase_if(Script.Plans, [](const ScriptState::Plan& p) { return p.Key <= 0 || p.Key >= 256; });
        std::ranges::stable_sort(Script.Plans, {}, &ScriptState::Plan::At);
    }
    const double time = ChartNowTime(1000);
    while (Script.Next < Script.Plans.size() && Script.Plans[Script.Next].At <= time) {
        const int key = Script.Plans[Script.Next].Key;
        // 直前の Proc で押したキーは、いったん離してから押す (押しっぱなしだと 1 回にしか数えない)
        if (std::ranges::find(released, key) != released.end() || std::ranges::find(Script.Pressed, key) != Script.Pressed.end()) { break; }
        __gotkeyboardinput[key] = 1;
        Script.Pressed.push_back(key);
        ++Script.Next;
    }
}

// 1 行を進める。待っている間は false を返す (時間切れは呼ぶ側で調べる)
bool Game::ScriptLine(const std::string& line, double elapsed) {
    std::istringstream in(line);
    std::string op, a;
    in >> op >> a;
    std::string rest;
    std::getline(in >> std::ws, rest);
    auto check = [&](bool ok, const std::string& detail) {
        ++Script.Checks;
        if (!ok) { ++Script.Failed; }
        Script.Log.push_back(std::string(ok ? "ok   " : "NG   ") + line + (detail.empty() ? "" : "  (" + detail + ")"));
    };
    auto fail = [&](const std::string& why) { ++Script.Failed; Script.Log.push_back("NG   " + line + "  (" + why + ")"); };
    auto settled = [&](Scene scene) { return NowScene == scene && MemScene == scene && !Fade.PendingScene; };
    auto chartCount = [&] {
        std::function<size_t(const BoxData&)> count = [&](const BoxData& box) -> size_t {
            if (!box.IsGenre()) { return 1; }
            size_t n = 0;
            for (const auto& child : box.GetGenre()->Datas) { n += count(*child); }
            return n;
        };
        size_t n = 0;
        for (const auto& box : TempBoxDatas) { n += count(*box); }
        return n;
    };

    if (op == "wait") {
        const auto scene = SceneByName(a);
        if (!scene) { fail("場面の名前が違います"); return true; }
        return settled(*scene) && elapsed > 0.3;
    }
    if (op == "goto") {
        const auto scene = SceneByName(a);
        if (!scene) { fail("場面の名前が違います"); return true; }
        PrevScene = NowScene;
        NowScene = *scene;
        return true;
    }
    if (op == "key") {
        const int vk = KeyByName(a);
        if (vk <= 0) { fail("キーの名前が違います"); return true; }
        PostMessageW((HWND)sys::NativeWindow(), WM_KEYDOWN, (WPARAM)vk, 1);
        Script.KeyUps.push_back({ SteadyClock::now() + std::chrono::milliseconds(80), vk });
        Script.Hold = SteadyClock::now() + std::chrono::milliseconds(300);
        return true;
    }
    if (op == "sleep") { return elapsed >= svtov<double>(a); }
    if (op == "loaded") { return !CatalogLoading() && elapsed > 0.1; }
    if (op == "select") {
        if (CatalogLoading() && TempBoxDatas.empty()) { return false; }
        const std::string title = rest.empty() ? a : a + " " + rest;
        for (auto& box : TempBoxDatas) { if (box->IsGenre()) { box->GetGenre()->IsOpen = true; } }
        BoxDatasUpdate();
        for (int i = 0; i < (int)BoxDatas.size(); ++i) {
            if (!BoxDatas[i]->IsGenre() && BoxDatas[i]->GetChart()->Title == title) { BoxDataIndex = i; return true; }
        }
        if (elapsed < 5) { return false; }      // 一覧に入るのを少し待つ
        fail("一覧にありません");
        return true;
    }
    if (op == "course") { CourseIndex = (size_t)std::clamp(svtov<int>(a), 0, (int)CourseType::Count - 1); return true; }
    if (op == "play") { PrevScene = NowScene; NowScene = Scene::Loading; return true; }
    if (op == "answer") { Script.ImportAnswer = a == "yes" ? IDYES : a == "no" ? IDNO : IDCANCEL; return true; }
    if (op == "seek") { ReplaySeek(svtov<double>(a)); return true; }
    if (op == "auto") { Config.AutoPlay = a == "on"; return true; }
    if (op == "jiro") { Config.JiroChartMode = a == "on"; return true; }
    if (op == "stall") { std::this_thread::sleep_for(std::chrono::milliseconds(svtov<int>(a))); return true; }
    if (op == "hit") { Script.Hit = a == "on"; Script.PlannedSong = SIZE_MAX; return true; }
    if (op == "playing") { return settled(Scene::Playing) && Chart.NowTime.IsRunning() && ChartNowTime(1000) > svtov<double>(a); }
    if (op == "dan") { return settled(Scene::Playing) && Dan.Active && (int)Dan.SongIndex == svtov<int>(a) && Chart.NowTime.IsRunning() && ChartNowTime(1000) > 300; }
    if (op == "reload") { ReloadCharts("譜面を読み直しました"); return true; }
    if (op == "write") {
        const fs::path path = GetExecutablePath() / U8ToPath(a);
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary);
        out << "TITLE:" << rest << "\nBPM:120\nWAVE:a.ogg\nCOURSE:Oni\nLEVEL:3\n#START\n1111,\n#END\n";
        if (!out) { fail("書けません"); }
        return true;
    }
    if (op == "copy") {
        std::error_code ec;
        const fs::path dest = GetExecutablePath() / U8ToPath(rest);
        fs::create_directories(dest.parent_path(), ec);
        fs::copy_file(Script.File.parent_path() / U8ToPath(a), dest, fs::copy_options::overwrite_existing, ec);
        if (ec) { fail("写せません"); }
        return true;
    }
    if (op == "import") {
        if (ImportTask.valid()) { return false; }
        std::istringstream args(rest);
        std::string folder;
        args >> folder;
        const fs::path dest = GetExecutablePath() / U8ToPath(folder);
        std::error_code ec;
        fs::create_directories(dest, ec);
        ImportStart({ PathToU8(Script.File.parent_path() / U8ToPath(a)) }, dest, {});
        return true;
    }
    if (op == "imported") { return !ImportTask.valid() && elapsed > 0.1; }
    if (op == "replay") {
        ReplayPanelOpen(a);
        if (Replay.List.empty()) { fail("リプレイがありません"); return true; }
        ReplayStart(Replay.List.front().Path, false);
        if (!Replay.Pending) { fail("始められません: " + Replay.Message); }
        return true;
    }
    if (op == "button") {
        if (Script.Mouse) { return false; }
        if (NowScene != Scene::Editor || !Editor.Open) { fail("譜面制作を開いていません"); return true; }
        for (const auto& b : EditorButtons()) {
            if (magic_enum::enum_name(b.Icon) != a || (b.Icon == EditorIcon::Note && (rest.empty() || b.Note != rest.front()))) { continue; }
            Script.Mouse = true;
            Script.MouseX = (int)std::lround((b.Rect.L + b.Rect.R) * 0.5f);
            Script.MouseY = (int)std::lround((b.Rect.T + b.Rect.B) * 0.5f);
            Script.MouseButtons = sys::MouseLeft;
            Script.MouseFrames = 2;
            return true;
        }
        fail("そのボタンがありません");
        return true;
    }
    if (op == "tap") {
        if (NowScene != Scene::Editor || !Editor.Open) { fail("譜面制作を開いていません"); return true; }
        const bool right = line.ends_with(" right");
        std::istringstream args(a + " " + rest);
        for (std::string at; args >> at && at != "right";) {
            const size_t colon = at.find(':');
            const int measure = svtov<int>(at), slot = colon == std::string::npos ? 0 : svtov<int>(std::string_view(at).substr(colon + 1));
            const int row = EditorMeasureRow(measure);
            if (row < 0) { fail("その小節が見えていません"); return true; }
            const UIRect lane = EditorLane(row);
            float wx = 0, wy = 0;
            gfx::LogicalToWindow(EditorX(lane, (slot + 0.5) / std::max(EditorDivOf(measure), 1)), (lane.T + lane.B) * 0.5f, wx, wy);
            const LPARAM pos = MAKELPARAM((int)std::lround(wx), (int)std::lround(wy));
            HWND hwnd = (HWND)sys::NativeWindow();
            PostMessageW(hwnd, WM_MOUSEMOVE, 0, pos);
            PostMessageW(hwnd, right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, right ? MK_RBUTTON : MK_LBUTTON, pos);
            PostMessageW(hwnd, right ? WM_RBUTTONUP : WM_LBUTTONUP, 0, pos);
        }
        return true;
    }
    if (op == "press") {
        std::istringstream args(a + " " + rest);
        for (std::string chord; args >> chord;) {
            std::vector<int> keys;
            std::istringstream names(chord);
            for (std::string name; std::getline(names, name, '+');) { keys.push_back(KeyByName(name)); }
            if (keys.empty() || std::ranges::any_of(keys, [](int vk) { return vk <= 0; })) { fail("キーの名前が違います"); return true; }
            // lParam: 30 ビット目 = 前から押していた、31 ビット目 = 離した (Windows が送るものと同じ)
            for (const int vk : keys) { PostMessageW((HWND)sys::NativeWindow(), WM_KEYDOWN, (WPARAM)vk, 1); }
            for (const int vk : keys) { PostMessageW((HWND)sys::NativeWindow(), WM_KEYUP, (WPARAM)vk, (LPARAM)0xC0000001); }
        }
        return true;
    }
    if (op == "click" || op == "note") {
        if (Script.Mouse) { return false; }     // 前のクリックが終わるまで待つ
        std::istringstream args(rest);
        std::string b, c;
        args >> b >> c;
        int x = 0, y = 0;
        if (op == "click") { x = svtov<int>(a); y = svtov<int>(b); }
        else {
            const int measure = svtov<int>(a), slot = svtov<int>(b);
            const int row = EditorMeasureRow(measure);
            if (NowScene != Scene::Editor || !Editor.Open || row < 0) { fail("その小節が見えていません"); return true; }
            const UIRect lane = EditorLane(row);
            x = (int)std::lround(EditorX(lane, (slot + 0.5) / std::max(EditorDivOf(measure), 1)));
            y = (int)std::lround((lane.T + lane.B) * 0.5f);
        }
        Script.Mouse = true;
        Script.MouseX = x;
        Script.MouseY = y;
        Script.MouseButtons = (op == "click" ? b == "right" || c == "right" : c == "right") ? sys::MouseRight : sys::MouseLeft;
        Script.MouseFrames = 2;
        return true;
    }
    if (op == "editor") {
        if (!EditorOpen(GetExecutablePath() / U8ToPath(a))) { fail("開けません: " + Editor.Message); return true; }
        EditorReturnScene = NowScene;
        NowScene = Scene::Editor;
        return true;
    }
    if (op == "mouse") {
        Script.MouseMessages = a == "messages";
        sys::SetMouseFromMessagesOnly(Script.MouseMessages);
        return true;
    }
    if (op == "framerate") {
        Config.FrameRate = std::clamp(svtov<int>(a), 0, 1000);
        Config.WaitVSync = false;
        Config.FastInput = false;
        gfx::SetVSync(false);
        return true;
    }
    if (op == "shot") {
        // framerate の後に使う (描いてから Proc を呼ぶので、描き終わった画面を読める)
        const gfx::Image image = gfx::ReadPixels(0, 0, (int)Skin.Info.Resolution.X, (int)Skin.Info.Resolution.Y);
        BITMAPFILEHEADER file{ 0x4D42, 0, 0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) };
        BITMAPINFOHEADER info{ sizeof(BITMAPINFOHEADER), image.W, -image.H, 1, 32, BI_RGB };
        file.bfSize = file.bfOffBits + (DWORD)(image.Pixels.size() * 4);
        std::ofstream out(Script.Report.parent_path() / U8ToPath(a), std::ios::binary);
        out.write((const char*)&file, sizeof(file)).write((const char*)&info, sizeof(info));
        out.write((const char*)image.Pixels.data(), (std::streamsize)image.Pixels.size() * 4);
        if (!out || image.Pixels.empty()) { fail("画面を読めません"); }
        return true;
    }
    if (op == "vsync") {
        // ふだんの設定と同じ道 (垂直同期と高速入力)
        Config.WaitVSync = Config.FastInput = a == "on";
        gfx::SetVSync(Config.WaitVSync);
        return true;
    }
    if (op == "fps") {
        const auto now = SteadyClock::now();
        const double seconds = std::chrono::duration<double>(now - Script.FramesFrom).count();
        if (Script.FramesFrom != SteadyClock::time_point{} && seconds > 0) {
            char text[64];
            std::snprintf(text, sizeof(text), "%.0f fps (%.2f ms)", Script.Frames / seconds, seconds * 1000.0 / std::max<size_t>(Script.Frames, 1));
            PROCESS_MEMORY_COUNTERS memory{};
            memory.cb = sizeof(memory);
            K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
            Script.Log.push_back("     " + a + ": " + text + " / 処理 " + std::to_string((int)NowTPS) + " 回/秒 / 元に戻す " + std::to_string(Editor.Undo.size()) + " / メモリ " + std::to_string(memory.WorkingSetSize >> 20) + " MB");
        }
        Script.Frames = 0;
        Script.FramesFrom = now;
        return true;
    }
    if (op == "room") {
        const fs::path share = Script.Report.parent_path() / "room-code.txt";
        if (a == "host") { OnlineHostRoom(); return true; }
        if (a == "newid") { Online.Relay.UseNewDeviceId(); return true; }
        if (a == "relay") { Online.Relay.UseRelayOnly(); return true; }
        if (a == "join") { OnlineJoinRoom(rest); return true; }
        if (a == "write") {
            if (Online.RoomCode.empty() && !Online.Status.empty()) { fail(Online.Status); return true; }
            if (Online.RoomCode.empty()) { return false; }
            const fs::path temp = Script.Report.parent_path() / "room-code.tmp";
            std::ofstream(temp, std::ios::binary) << fasnet::FormatRoomCode(Online.RoomCode);
            std::error_code ec;
            fs::rename(temp, share, ec);        // 書きかけを読ませない
            if (ec) { fail("部屋コードを書けません"); }
            return true;
        }
        if (a == "wait") { std::error_code ec; return fs::is_regular_file(share, ec); }
        if (a == "read") {
            std::ifstream in(share, std::ios::binary);
            std::string code;
            if (!std::getline(in, code)) { return false; }
            OnlineJoinRoom(code);
            return true;
        }
        if (a == "members") {
            if (!IsMulti && !Online.Status.empty()) { fail(Online.Status); return true; }
            if (!IsMulti || Online.Room.Players.size() != (size_t)svtov<int>(rest)) { return false; }
            const int route = Online.Relay.Status().Route;
            Script.Log.push_back("     " + line + " (" + std::to_string(elapsed) + " 秒" + (route == 1 ? " / 直接" : route == 2 ? " / 中継" : "") + ")");
            return true;
        }
        if (a == "ready") { return IsHost() && Online.Room.CanStart(); }
        if (a == "failed") {
            if (Online.Status.empty()) { return false; }
            check(Online.Status.find(rest) != std::string::npos, "[" + Online.Status + "]");
            return true;
        }
        fail("room の種類が違います");
        return true;
    }
    if (op == "log") {
        std::string judged;
        if (!Chart.Judge.empty()) {     // 演奏する前は空
            const auto& judge = Chart.Judge[0];
            judged = " / 良 " + std::to_string(judge.Good) + " 可 " + std::to_string(judge.Ok) + " 不可 " + std::to_string(judge.Bad) + " スコア " + std::to_string(judge.Score);
        }
        Script.Log.push_back("     " + a + ": 場面 " + std::string(magic_enum::enum_name(NowScene)) + " / 譜面 " + std::to_string(chartCount())
            + judged + (Config.AutoPlay ? " / オート" : "") + (Replay.Playing ? " / リプレイ " + Replay.Source.Info.Date + (Replay.Source.Info.Play.AutoPlay ? " (オート)" : "") : std::string())
            + (SelectMessage.empty() ? "" : " / お知らせ [" + SelectMessage + "]"));
        return true;
    }
    if (op == "expect") {
        std::istringstream args(rest);
        std::string b, c;
        args >> b >> c;
        if (a == "song") {
            const bool ok = Chart.SongData.Handle != -1 && snd::Data(Chart.SongData.Handle) != nullptr;
            check(ok, ok ? PathToU8(U8ToPath(Chart.SongData.FilePath).filename()) : "音源を読めていません: " + Chart.SongData.FilePath);
        }
        else if (a == "charts") {
            if (CatalogLoading()) { return false; }
            check(chartCount() == (size_t)svtov<int>(b), std::to_string(chartCount()) + " 譜面");
        }
        else if (a == "best") {
            const auto best = ScoreDataLoad(GetExecutablePath() / U8ToPath(b), svtov<int>(c));
            check(best.Score > 0, "スコア " + std::to_string(best.Score) + " / 王冠 " + std::to_string(best.Crown));
        }
        else if (a == "replays") {
            ReplayPanelOpen(b);
            const size_t count = Replay.List.size();
            Replay.Open = false;
            check(count == (size_t)svtov<int>(c), std::to_string(count) + " 本");
        }
        else if (a == "message") {
            const std::string want = rest.substr(std::min(rest.size(), b.size())).empty() ? b : rest;
            check(SelectMessage.find(want) != std::string::npos, "[" + SelectMessage + "]");
        }
        else if (a == "lanes") {
            check(LaneCount() == (size_t)svtov<int>(b), std::to_string(LaneCount()) + " レーン" + (IsMulti ? " / RTT " + std::to_string((int)Online.RttMs) + " ms" : ""));
        }
        else if (a == "bad") {
            const uint64_t bad = Chart.Judge.empty() ? 0 : Chart.Judge[0].Bad;
            check(bad == (uint64_t)svtov<int>(b), "不可 " + std::to_string(bad));
        }
        else if (a == "good") {
            const uint64_t good = Chart.Judge.empty() ? 0 : Chart.Judge[0].Good;
            check(good == (uint64_t)svtov<int>(b), "良 " + std::to_string(good));
        }
        else if (a == "same") {
            const auto& h = Replay.Source.Info;
            const bool ok = Replay.Playing && !Chart.Judge.empty() && Chart.Judge[0].Score == h.Score && Chart.Judge[0].Good == h.Good && Chart.Judge[0].Ok == h.Ok
                && Chart.Judge[0].Bad == h.Bad && Chart.Judge[0].MaxCombo == h.MaxCombo && (h.Play.AutoPlay || Chart.Judge[0].Roll == h.Roll);
            check(ok, "記録 " + std::to_string(h.Score) + " / 今回 " + std::to_string(Chart.Judge.empty() ? 0 : Chart.Judge[0].Score));
        }
        else if (a == "time") {
            const double now = ChartNowTime(1000);
            check(NowScene == Scene::Playing && now >= svtov<double>(b) && now <= svtov<double>(c), std::to_string((int)now) + " ms");
        }
        else if (a == "sounding") {
            const bool on = Chart.SongData.IsPlay();
            const int gap = on ? (int)std::lround(snd::PositionMs(Chart.SongData.Handle) - Chart.SongData.StartMilliseconds - (ChartNowTime(1000) - Chart.SongBlankTime)) : 0;
            check(on == (b == "on") && std::abs(gap) < 60, on ? "曲と譜面のずれ " + std::to_string(gap) + " ms" : "鳴っていない");
        }
        else if (a == "content") {
            std::ifstream in(GetExecutablePath() / U8ToPath(b), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(text.find(c) != std::string::npos, std::to_string(text.size()) + " バイト");
        }
        else if (a == "auto") {
            check(Config.AutoPlay == (b == "on"), Config.AutoPlay ? "オート" : "オートでない");
        }
        else if (a == "notes") {
            size_t n = 0;
            if (const auto* course = EditorCourse()) { for (const auto& m : course->Measures) { n += m.Notes.size(); } }
            check(n == (size_t)svtov<int>(b), std::to_string(n) + " 個");
        }
        else if (a == "cursor") {
            check(Editor.CursorMeasure == svtov<int>(b) && Editor.CursorSlot == svtov<int>(c), std::to_string(Editor.CursorMeasure) + ":" + std::to_string(Editor.CursorSlot));
        }
        else if (a == "file") {
            std::error_code ec;
            check(fs::is_regular_file(GetExecutablePath() / U8ToPath(rest), ec), "");
        }
        else if (a == "nofile") {
            std::error_code ec;
            check(!fs::exists(GetExecutablePath() / U8ToPath(rest), ec), "");
        }
        else if (a == "noproblem") {
            std::string errors;
            for (const auto& e : TakeSilentErrors()) { errors += (errors.empty() ? "" : " / ") + e; }
            const bool notes = std::ranges::any_of(Script.Log, [](const std::string& l) { return l.starts_with("note "); });
            check(errors.empty() && !notes, errors);
        }
        else { fail("expect の種類が違います"); }
        return true;
    }
    fail("命令が違います");
    return true;
}

void Game::ScriptTick() {
    if (!Script.Active || Script.Done) { return; }
    ScriptKeys();
    if (Script.Mouse && Script.MouseMessages) {
        // ウィンドウの通知で送る: 移動 → 押す → (2 回の後) 離す → (2 回の後) 終わり
        HWND hwnd = (HWND)sys::NativeWindow();
        float wx = 0, wy = 0;
        gfx::LogicalToWindow((float)Script.MouseX, (float)Script.MouseY, wx, wy);
        const LPARAM at = MAKELPARAM((int)std::lround(wx), (int)std::lround(wy));
        const bool right = (Script.MouseButtons & sys::MouseRight) != 0;
        if (Script.MouseFrames == 2 && Script.MouseButtons != 0) {
            PostMessageW(hwnd, WM_MOUSEMOVE, 0, at);
            PostMessageW(hwnd, right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, right ? MK_RBUTTON : MK_LBUTTON, at);
        }
        if (--Script.MouseFrames <= 0) {
            if (Script.MouseButtons != 0) {
                PostMessageW(hwnd, right ? WM_RBUTTONUP : WM_LBUTTONUP, 0, at);
                Script.MouseButtons = 0;
                Script.MouseFrames = 2;
            }
            else { Script.Mouse = false; }
        }
    }
    else if (Script.Mouse && --Script.MouseFrames <= 0) {
        if (Script.MouseButtons != 0) { Script.MouseButtons = 0; Script.MouseFrames = 2; }     // 押した後、2 回は離した状態を見せる
        else { Script.Mouse = false; }
    }
    const auto now = SteadyClock::now();
    if (now < Script.Hold) { return; }
    if (Script.At >= Script.Lines.size()) {
        ScriptFinish();
        return;
    }
    if (Script.Fresh) { Script.LineStarted = now; Script.Fresh = false; }
    const double elapsed = std::chrono::duration<double>(now - Script.LineStarted).count();
    const std::string& line = Script.Lines[Script.At];
    if (!ScriptLine(line, elapsed)) {
        if (elapsed > 60) {
            ++Script.Failed;
            Script.Log.push_back("NG   " + line + "  (時間切れ: 場面 " + std::string(magic_enum::enum_name(NowScene)) + ")");
            ScriptFinish();
        }
        return;
    }
    ++Script.At;
    Script.Fresh = true;
    // 途中で打ち切られても、どこまで進んだかが分かるように残す (終わる時に全部を書き直す)
    {
        std::ofstream progress(Script.Report, std::ios::binary | std::ios::trunc);
        progress << "\xEF\xBB\xBF";
        for (const auto& l : Script.Log) { progress << l << "\r\n"; }
        progress << "(途中: " << Script.At << " / " << Script.Lines.size() << " 行。最後の命令: " << line << ")\r\n";
    }
    if (Script.Failed >= 10) { Script.Log.push_back("NG が 10 個になったので止めます"); ScriptFinish(); return; }
    if (Script.Hold < now) { Script.Hold = now + std::chrono::milliseconds(100); }
}

#endif
