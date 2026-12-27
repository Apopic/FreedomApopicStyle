// 自動テスト: 画面や音を使わない部品 (Library の中身とサーバー) を確かめる。
//   UnitTests.exe            全部
//   UnitTests.exe 名前の一部  その名前を含むテストだけ
//   UnitTests.exe --no-network  サーバーに実際につなぐテストを除く
// 失敗が 1 つでもあれば終了コード 1。使うファイルは一時フォルダに作り、終わったら消す。
#include "../Library/RoomServer.hpp"
#include "../Library/ChartCatalog.hpp"
#include "../Library/ChartFile.hpp"
#include "../Library/ChartCheck.hpp"
#include "../Library/EditorAutosave.hpp"
#include "../Library/Gamepad.hpp"
#include "../Library/JiroNumber.hpp"
#include "../Library/OsuTaiko.hpp"
#include "../Library/P2pTunnel.hpp"
#include "../Library/RelayRoom.hpp"
#include "../Library/PathText.hpp"
#include "../Library/Replay.hpp"
#include "../Library/SafeFile.hpp"
#include "../Library/SongSort.hpp"
#include "../Library/TjaDocument.hpp"
#include <cstdio>
#include <functional>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

// ------------------------------------------------------------ 仕組み
namespace {
    struct TestCase { const char* Name; bool Network; void (*Run)(); };
    std::vector<TestCase>& Tests() { static std::vector<TestCase> list; return list; }
    struct Register { Register(const char* name, bool network, void (*run)()) { Tests().push_back({ name, network, run }); } };
    int g_Checks = 0, g_Failed = 0;
    void Report(bool ok, const char* expr, const char* file, int line) {
        ++g_Checks;
        if (!ok) { ++g_Failed; std::printf("    FAIL %s:%d  %s\n", file, line, expr); std::fflush(stdout); }
    }
    fs::path g_Temp;
    // テストごとの空のフォルダ
    fs::path TempDir(const char* name) {
        const fs::path dir = g_Temp / name;
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        return dir;
    }
    std::string ReadAll(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    void WriteAll(const fs::path& path, std::string_view bytes) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), (std::streamsize)bytes.size());
    }
    std::vector<uint8_t> Hex(std::string_view text) {
        std::vector<uint8_t> out;
        for (size_t i = 0; i + 1 < text.size(); i += 2) { out.push_back((uint8_t)std::stoi(std::string(text.substr(i, 2)), nullptr, 16)); }
        return out;
    }
    std::vector<std::string_view> Lines(std::string_view text) {
        std::vector<std::string_view> out;
        while (!text.empty()) {
            const size_t pos = text.find('\n');
            out.push_back(text.substr(0, pos));
            if (pos == std::string_view::npos) { break; }
            text.remove_prefix(pos + 1);
        }
        return out;
    }
}
#define CHECK(expr) Report(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define TEST(name) static void name(); static Register reg_##name(#name, false, name); static void name()
#define NETWORK_TEST(name) static void name(); static Register reg_##name(#name, true, name); static void name()

// ------------------------------------------------------------ ゲームパッド
TEST(Gamepad_Codes) {
    using namespace gamepad;
    CHECK(CodeCount == 22 && EndCode <= 0xDB);          // キーボードの使う番号と重ならない範囲に収まる
    CHECK(IsCode(Button1) && IsCode(AxisPlus) && !IsCode(FirstCode - 1) && !IsCode(EndCode) && !IsCode('D'));
    CHECK(Name(Button1) == "Pad 1" && Name(Button1 + 15) == "Pad 16" && !Name(HatLeft).empty() && Name('D').empty());
    CHECK(ButtonMask(1) == Bit(Button1) && ButtonMask(16) == Bit(Button1 + 15) && ButtonMask(0) == 0 && ButtonMask(17) == 0);
}
TEST(Gamepad_HatAndAxis) {
    using namespace gamepad;
    CHECK(HatMask(0, 8) == Bit(HatUp));
    CHECK(HatMask(1, 8) == (Bit(HatUp) | Bit(HatRight)));
    CHECK(HatMask(2, 8) == Bit(HatRight) && HatMask(4, 8) == Bit(HatDown) && HatMask(6, 8) == Bit(HatLeft));
    CHECK(HatMask(7, 8) == (Bit(HatUp) | Bit(HatLeft)));
    CHECK(HatMask(8, 8) == 0 && HatMask(15, 8) == 0 && HatMask(-1, 8) == 0);     // 範囲の外 = 押していない
    CHECK(HatMask(1, 4) == Bit(HatRight) && HatMask(3, 4) == Bit(HatLeft) && HatMask(4, 4) == 0);
    CHECK(AxisMask(128, 0, 255, 0) == 0 && AxisMask(255, 0, 255, 0) == Bit(AxisPlus) && AxisMask(0, 0, 255, 0) == Bit(AxisMinus));
    // 押した後は、少し戻しただけでは離した扱いにしない
    CHECK(AxisMask(190, 0, 255, 0) == 0 && AxisMask(190, 0, 255, Bit(AxisPlus)) == Bit(AxisPlus) && AxisMask(150, 0, 255, Bit(AxisPlus)) == 0);
    CHECK(AxisMask(-32768, -32768, 32767, 0) == Bit(AxisMinus) && AxisMask(5, 5, 5, 0) == 0);
}
TEST(Gamepad_State) {
    using namespace gamepad;
    State state;
    std::vector<Change> out;
    state.Update(1, Bit(Button1) | Bit(HatUp), out);
    CHECK(out.size() == 2 && out[0].Code == Button1 && out[0].Down && out[1].Code == HatUp && out[1].Down);
    out.clear();
    state.Update(1, Bit(Button1) | Bit(HatUp), out);
    CHECK(out.empty());                                 // 変わらなければ何も出さない
    state.Update(2, Bit(Button1), out);
    CHECK(out.empty());                                 // ほかの機器で既に押している
    state.Update(1, 0, out);
    CHECK(out.size() == 1 && out[0].Code == HatUp && !out[0].Down);     // 2 台目が押したままのボタンは離した扱いにしない
    out.clear();
    state.Remove(2, out);                               // 抜いた機器のボタンは離す
    CHECK(out.size() == 1 && out[0].Code == Button1 && !out[0].Down && state.Merged() == 0);
}

// ------------------------------------------------------------ 記録や設定の保存
static std::optional<std::string> ParseOk(const std::string& bytes) {
    return bytes.starts_with("OK:") ? std::optional<std::string>(bytes) : std::nullopt;
}
TEST(SafeFile_WriteKeepsBackup) {
    const fs::path file = TempDir("safefile1") / "data.json";
    CHECK(safefile::Write(file, "OK:1"));
    CHECK(ReadAll(file) == "OK:1" && !fs::exists(safefile::With(file, ".bak")) && !fs::exists(safefile::With(file, ".tmp")));
    CHECK(safefile::Write(file, "OK:2"));
    CHECK(ReadAll(file) == "OK:2" && ReadAll(safefile::With(file, ".bak")) == "OK:1");
    CHECK(safefile::Read(file, ParseOk) == std::optional<std::string>("OK:2"));
    CHECK(!safefile::Write(TempDir("safefile1b") / "no-such-folder" / "x", "OK"));      // 書けない場所
}
TEST(SafeFile_RestoresFromBackup) {
    const fs::path file = TempDir("safefile2") / "data.json";
    safefile::Write(file, "OK:1");
    safefile::Write(file, "OK:2");
    WriteAll(file, "broken");
    CHECK(safefile::Read(file, ParseOk) == std::optional<std::string>("OK:1"));
    CHECK(ReadAll(file) == "OK:1" && ReadAll(safefile::With(file, ".broken")) == "broken");     // 元に戻し、壊れた方も残す
    // 利用者が消した時は、バックアップから戻さない
    fs::remove(file);
    CHECK(!safefile::Read(file, ParseOk) && !fs::exists(file));
    // どちらも壊れている
    WriteAll(file, "x");
    WriteAll(safefile::With(file, ".bak"), "y");
    CHECK(!safefile::Read(file, ParseOk));
}

// ------------------------------------------------------------ リプレイ
static replay::Data SampleReplay() {
    replay::Data d;
    d.Info.Chart = "Songs/曲/a.tja";
    d.Info.ChartHash = 0xFEDCBA9876543210ull;
    d.Info.Course = 3;
    d.Info.Seed = 4000000000u;
    d.Info.Title = "題名";
    d.Info.Score = 123456;
    d.Info.Good = 10; d.Info.Ok = 2; d.Info.Bad = 1; d.Info.MaxCombo = 9;
    d.Info.Accuracy = 91.25;
    d.Info.Crown = 2;
    d.Info.Play.JudgeGood = 30;
    d.Info.Play.SongSpeed = 1.25;
    d.Info.Play.JiroChartMode = true;
    d.Info.Play.PlayerName = "名前";
    d.Songs = { { { 0, 10.5, 9.25, 0 }, { 10.5, 20, 19.5, 3 }, { 20, 20, 19.75, 1 | replay::LateFlag } }, {} };
    return d;
}
TEST(Replay_RoundTrip) {
    const replay::Data d = SampleReplay();
    const std::string bytes = replay::Encode(d);
    const auto back = replay::Decode(bytes);
    CHECK(back.has_value());
    if (!back) { return; }
    CHECK(back->Songs == d.Songs);
    CHECK(back->Info.Chart == d.Info.Chart && back->Info.ChartHash == d.Info.ChartHash && back->Info.Seed == d.Info.Seed && back->Info.Course == 3);
    CHECK(back->Info.Title == d.Info.Title && back->Info.Score == 123456 && back->Info.Accuracy == 91.25 && back->Info.Crown == 2);
    CHECK(back->Info.Play.JudgeGood == 30 && back->Info.Play.SongSpeed == 1.25 && back->Info.Play.JiroChartMode && back->Info.Play.PlayerName == "名前");
    CHECK(!back->Info.Play.AutoPlay && !back->Info.Play.TrainingMode);
    // オートの演奏: 打鍵は無く、オートだったことを残す (再生する時にオートで演奏し直す)
    replay::Data automatic = d;
    automatic.Info.Play.AutoPlay = true;
    automatic.Info.Play.TrainingMode = true;
    automatic.Songs = { {} };
    const auto autoBack = replay::Decode(replay::Encode(automatic));
    CHECK(autoBack && autoBack->Info.Play.AutoPlay && autoBack->Info.Play.TrainingMode && autoBack->Songs.size() == 1 && autoBack->Songs[0].empty());
    // 途中で切れたファイル・別のファイルは読まない
    CHECK(!replay::Decode(std::string_view(bytes).substr(0, bytes.size() - 3)));
    CHECK(!replay::Decode("FASREPL1") && !replay::Decode("") && !replay::Decode(std::string(64, 'x')));
    // 時刻が逆戻りする記録は読まない
    replay::Data bad = d;
    bad.Songs[0][1].Proc = 5;
    CHECK(!replay::Decode(replay::Encode(bad)));
}
TEST(Replay_HashIgnoresLineEndings) {
    CHECK(replay::Hash("a\r\nb\r\n") == replay::Hash("a\nb\n"));
    CHECK(replay::Hash("a\nb") != replay::Hash("a\nc") && replay::Hash("") != replay::Hash("a"));
}
TEST(Replay_FilesAndPrune) {
    const fs::path dir = TempDir("replay");
    replay::Data d = SampleReplay();
    for (int i = 1; i <= 5; ++i) {
        d.Info.Keep = i == 1;       // いちばん古いものに「残す」を付ける
        CHECK(replay::Save(dir / ("2026010" + std::to_string(i) + "_000000" + replay::Extension), d));
    }
    WriteAll(dir / "note.txt", "x");
    const auto list = replay::List(dir);
    CHECK(list.size() == 5 && list.front().Path.filename().string().starts_with("20260105"));      // 新しい順
    CHECK(replay::Load(list.front().Path).has_value() && !fs::exists(dir / "20260105_000000.fasreplay.tmp"));
    CHECK(replay::Prune(dir, 0) == 0 && replay::Files(dir).size() == 5);
    CHECK(replay::Prune(dir, 2) == 2);
    const auto left = replay::Files(dir);
    CHECK(left.size() == 3 && left[0].filename().string().starts_with("20260105") && left[2].filename().string().starts_with("20260101"));
}
TEST(Replay_PruneAutoSeparately) {
    // オートをいくつ残しても、自分で叩いたリプレイは消えない
    const fs::path dir = TempDir("replayauto");
    replay::Data d = SampleReplay();
    auto save = [&](int day, bool automatic) {
        d.Info.Play.AutoPlay = automatic;
        CHECK(replay::Save(dir / ("202601" + std::to_string(day) + "_000000" + replay::Extension), d));
    };
    save(10, false);
    save(11, false);
    for (int day = 12; day <= 17; ++day) { save(day, true); }
    CHECK(replay::Prune(dir, 5, 2) == 4);
    const auto left = replay::Files(dir);
    CHECK(left.size() == 4 && left[0].filename().string().starts_with("20260117") && left[1].filename().string().starts_with("20260116")
        && left[2].filename().string().starts_with("20260111") && left[3].filename().string().starts_with("20260110"));
    // 残す数の方が少なければ、オートもその数まで
    CHECK(replay::Prune(dir, 1, 20) == 2 && replay::Files(dir).size() == 2);
}

// ------------------------------------------------------------ パスと文字コード
TEST(PathText_RoundTrip) {
    // Shift_JIS で表せない文字 (絵文字・異体字・ハングル) を含む名前
    const std::string name = "🎵 髙橋 한글 ♪/曲.tja";
    const fs::path path = pathtext::FromU8(name);
    CHECK(pathtext::ToU8Generic(path) == name);
    CHECK(pathtext::ToU8(path.filename()) == "曲.tja");
    CHECK(path == fs::path(std::u8string(name.begin(), name.end())));
    CHECK(pathtext::ToU8(fs::path()).empty() && pathtext::FromU8("").empty());
    CHECK(pathtext::ValidUtf8(name) && pathtext::ValidUtf8(""));
    CHECK(pathtext::ToUtf16("a🎵") == u"a\U0001F3B5");
    CHECK(pathtext::FromUtf16(std::u16string_view(u"a\U0001F3B5髙")) == "a🎵髙");
    CHECK(catalog::Extension(pathtext::FromU8("曲🎵.TJA")) == ".tja" && catalog::Extension(pathtext::FromU8("a.한글")) == ".한글");
    CHECK(catalog::Key(pathtext::FromU8("Songs/髙/../髙/🎵.tja")) == "Songs/髙/🎵.tja");
}
TEST(PathText_BrokenInputDoesNotThrow) {
    // 壊れた UTF-8: 短くできる形・サロゲート・途中で切れた文字・範囲外
    for (const char* bad : { "\xC0\xAF", "\xED\xA0\x80", "\xE3\x81", "\xF4\x90\x80\x80", "\xFF", "a\x80" }) { CHECK(!pathtext::ValidUtf8(bad)); }
    CHECK(pathtext::ToUtf16("a\xFF" "b") == u"a\uFFFD" u"b");
    CHECK(pathtext::FromUtf16(std::u16string_view(u"a\xD800" u"b")) == "a\xEF\xBF\xBD" "b");     // 組になっていないサロゲート
    bool threw = false;
    try {
        // 古い版が Shift_JIS で書いた名前 ("曲.tja") は Shift_JIS として読む
        const fs::path old = pathtext::FromU8("Songs/\x8B\xC8.tja");
        // Shift_JIS としても読めない時は ASCII 以外を _ にする
        const fs::path broken = pathtext::FromU8("a\x81");
#ifdef _WIN32
        CHECK(pathtext::ToU8Generic(old) == "Songs/曲.tja");
        CHECK(pathtext::ToU8(broken) == "a_");
        // 組になっていないサロゲートを含むファイル名 (Windows では作れてしまう) でも止まらない
        const fs::path lone(std::wstring(L"a\xD800" L"b.tja"));
        CHECK(pathtext::ToU8(lone) == "a\xEF\xBF\xBD" "b.tja" && catalog::Extension(lone) == ".tja" && !catalog::Key(lone).empty());
#else
        CHECK(!old.empty() && !broken.empty());
#endif
    }
    catch (...) { threw = true; }
    CHECK(!threw);
}
TEST(PathText_FilesWithUnicodeNames) {
    // 実際のファイルで: 作れる・一覧に出る・読める
    const std::string folder = "🎵 髙 한글", file = "曲♪🎵.tja";
    const fs::path dir = TempDir("pathtext") / pathtext::FromU8(folder);
    std::error_code ec;
    CHECK(fs::create_directories(dir, ec) && !ec);
    WriteAll(dir / pathtext::FromU8(file), "TITLE:T");
    const auto snap = catalog::Scan({ dir.parent_path() });
    CHECK(snap.Complete && snap.Entries.size() == 1);
    if (snap.Entries.size() != 1) { return; }
    const std::string key = snap.Entries.begin()->first;
    CHECK(key.ends_with(folder + "/" + file));
    CHECK(ReadAll(pathtext::FromU8(key)) == "TITLE:T");
}

// ------------------------------------------------------------ 譜面のヘッダ (選曲画面の一覧に使う情報)
TEST(ChartFile_Header) {
    using chartfile::CourseType;
    const fs::path dir = TempDir("chartfile") / pathtext::FromU8("譜面 🎵");
    fs::create_directories(dir);
    const fs::path file = dir / pathtext::FromU8("曲 髙.tja");
    WriteAll(file, "\xEF\xBB\xBF" "TITLE:--タイトル🎵\nSUBTITLE:--髙橋 한글\nGENRE:J-POP\nBPM:120\nWAVE:音源 한.ogg\nBGMOVIE:動画.mp4\nDEMOSTART:12.5\nSONGVOL:80\n"
        "COURSE:Oni\nLEVEL:9\nBALLOON:5,10\nSCOREINIT:1000\n#START\n1111,\n#BPMCHANGE 240\n#BRANCHSTART p,1,2\n#N\n1111,\n#E\n2222,\n#M\n3333,\n#BRANCHEND\n1, // コメントの 1234 は数えない\n#END\n"
        "COURSE:Easy\nLEVEL:2\n#START\n10,\n#END\n");
    chartfile::ChartData c;
    chartfile::Measure measure;
    measure.PlayingTitle = measure.PlayingSubtitle = measure.ResultTitle = [](std::string_view s) { return s.size(); };
    measure.ResultSubtitle = [](std::string_view s) { return s.size() * 2; };
    CHECK(c.Load(file, nullptr, &measure));
    CHECK(c.Title == "タイトル🎵" && !c.TitleDisplay && c.Subtitle == "髙橋 한글" && !c.SubtitleDisplay && c.Genre == "J-POP");
    CHECK(c.TitleStrlen.Playing == c.Title.size() && c.SubtitleStrlen.Result == c.Subtitle.size() * 2);
    CHECK(c.SongPath == dir / pathtext::FromU8("音源 한.ogg") && pathtext::ToU8(c.MoviePath.filename()) == "動画.mp4" && c.ChartPath == file);
    CHECK(c.DemoStart == 12.5 && c.SongVolume == 80 && c.MinBPM == 120 && c.MaxBPM == 240 && !c.IsDan);
    const auto& oni = c.Courses[(size_t)CourseType::Oni];
    CHECK(oni.IsPlayable && oni.Level == 9 && oni.AddScore == 1000 && oni.Balloons == (std::vector<uint64_t>{ 5, 10 }));
    CHECK(oni.NoteCount == 9);      // 分岐は普通譜面だけを数える
    CHECK(c.Courses[(size_t)CourseType::Easy].IsPlayable && c.Courses[(size_t)CourseType::Easy].Level == 2 && c.Courses[(size_t)CourseType::Easy].NoteCount == 1);
    CHECK(!c.Courses[(size_t)CourseType::Hard].IsPlayable);
    // 一覧のキャッシュに書いて読み戻す (文字幅はキャッシュしない)
    chartfile::ChartData back;
    CHECK(back.FromCache(c.ToCache()));
    CHECK(back.Title == c.Title && back.Subtitle == c.Subtitle && back.SongPath == c.SongPath && back.MoviePath == c.MoviePath && back.MaxBPM == 240);
    CHECK(back.Courses[(size_t)CourseType::Oni].NoteCount == 9 && back.Courses[(size_t)CourseType::Oni].Balloons == oni.Balloons);
    CHECK(!chartfile::ChartData().FromCache(chartfile::json::object()));
    chartfile::ChartData missing;
    CHECK(!missing.Load(dir / "missing.tja") && !missing.LoadError.empty());
}
TEST(ChartFile_Dan) {
    using chartfile::ExamTypes;
    using chartfile::ExamRange;
    const fs::path dir = TempDir("chartfile_dan");
    const fs::path file = dir / "dan.tja";
    WriteAll(file, "TITLE:段位\nBPM:120\nCOURSE:Dan\nLEVEL:1\nEXAM1:g,95,98,m\n#START\n"
        "#NEXTSONG 一曲目🎵,sub,J-POP,一 髙.ogg,3080,10,6,Oni\nEXAM2:jb,10,5,l\n1111,\n"
        "#NEXTSONG 二曲目,,アニメ,二 한.ogg,3300,0,7\n2222,\n#END\n");
    chartfile::ChartData c;
    CHECK(c.Load(file));
    CHECK(c.IsDan && c.Courses[(size_t)chartfile::CourseType::Dan].IsPlayable);
    CHECK(c.ExamDatas.size() == 1 && c.ExamDatas[0].ExamType == ExamTypes::Accuracy && c.ExamDatas[0].Range == ExamRange::More && c.ExamDatas[0].PassVal[1] == 98);
    CHECK(c.DanSongs.size() == 2);
    if (c.DanSongs.size() != 2) { return; }
    const auto& one = c.DanSongs[0];
    CHECK(one.Title == "一曲目🎵" && one.Subtitle == "sub" && one.Genre == "J-POP" && one.WavePath == dir / pathtext::FromU8("一 髙.ogg"));
    CHECK(one.ScoreInit == 3080 && one.ScoreDiff == 10 && one.Level == 6 && one.Course == "Oni");
    CHECK(one.Exams.size() == 1 && one.Exams[0].ExamType == ExamTypes::Bad && one.Exams[0].Range == ExamRange::Less && one.Exams[0].PassVal[0] == 10);
    CHECK(c.DanSongs[1].Exams.empty() && c.DanSongs[1].Level == 7 && pathtext::ToU8(c.DanSongs[1].WavePath.filename()) == "二 한.ogg");
    chartfile::ChartData back;
    CHECK(back.FromCache(c.ToCache()) && back.DanSongs.size() == 2 && back.DanSongs[0].WavePath == one.WavePath && back.DanSongs[0].Exams.size() == 1 && back.ExamDatas.size() == 1);
    chartfile::ExamData exam;
    CHECK(!chartfile::ChartData::ParseExam("x,1,2", exam) && !chartfile::ChartData::ParseExam("jb,1", exam));
}

// ------------------------------------------------------------ 並べ替え
TEST(SongSort_Arrange) {
    const std::vector<std::optional<double>> keys = { 3.0, std::nullopt, 1.0, 3.0, std::nan(""), 2.0 };
    CHECK(songsort::Arrange(keys, false) == (std::vector<size_t>{ 2, 5, 0, 3, 1, 4 }));    // 値の無いものは最後、同じ値は元の順
    CHECK(songsort::Arrange(keys, true) == (std::vector<size_t>{ 0, 3, 5, 2, 1, 4 }));
    CHECK(songsort::Arrange({}, false).empty());
    CHECK(songsort::FromInt(-1) == songsort::Order::Standard && songsort::FromInt(999) == songsort::Order::Standard);
    CHECK(songsort::Descending(songsort::Order::LevelDesc) && !songsort::Descending(songsort::Order::LevelAsc));
}

// ------------------------------------------------------------ 譜面 (TJA)
TEST(Tja_ParseAndWrite) {
    const std::string source = "TITLE:T\nBPM:120\nWAVE:a.ogg\nCOURSE:Oni\nLEVEL:5\n#START\n1010,\n#BPMCHANGE 180\n2000,\n,\n#END\n";
    const auto doc = tja::Document::Parse(Lines(source));
    CHECK(doc.Courses.size() == 1);
    if (doc.Courses.size() != 1) { return; }
    const auto& m = doc.Courses[0].Measures;
    CHECK(m.size() == 3);
    if (m.size() != 3) { return; }
    CHECK(m[0].Notes.size() == 2 && m[0].Notes[1].Type == '1' && m[0].Notes[1].Num * 2 == m[0].Notes[1].Den);
    CHECK(m[1].Notes.size() == 1 && m[1].Notes[0].Type == '2' && m[1].Commands.size() == 1 && m[1].Commands[0].Text == "#BPMCHANGE 180");
    CHECK(m[2].Notes.empty());
    CHECK(tja::Document::GetValue(doc.Header, "TITLE") == "T");
    // 書いて読み直しても変わらない
    const std::string written = doc.Write();
    CHECK(tja::Document::Parse(Lines(written)).Write() == written);
}
TEST(Tja_LineLengthForJiro) {
    // 次郎は 1 行 512 文字までしか読めない: 細かい小節も 1 行 510 文字以内で書く
    tja::Document doc = tja::Document::NewChart("T", "a.ogg", 1);
    auto& m = doc.Courses[0].Measures[0];
    for (int i = 0; i < 1000; i += 7) { tja::Document::SetNote(m, i, 1000, '1'); }
    const std::string written = doc.Write();
    size_t longest = 0;
    for (const auto line : Lines(written)) { longest = std::max(longest, line.size()); }
    CHECK(longest <= (size_t)tja::Document::MaxLineLength);
    const auto back = tja::Document::Parse(Lines(written));
    size_t notes = 0;
    for (const auto& measure : back.Courses[0].Measures) { notes += measure.Notes.size(); }
    CHECK(notes == m.Notes.size());
}
TEST(Tja_JiroNumbers) {
    CHECK(JiroFraction(8, 4) == (std::pair<int64_t, int64_t>{ 2, 1 }));
    CHECK(JiroFraction(4, -3) == (std::pair<int64_t, int64_t>{ -4, 3 }) && JiroFraction(-6, 4) == (std::pair<int64_t, int64_t>{ -3, 2 }));
    CHECK(JiroFraction(0, 5) == (std::pair<int64_t, int64_t>{ 0, 1 }) && JiroFraction(3, 0) == (std::pair<int64_t, int64_t>{ 0, 1 }));
    for (const auto& [n, d] : { std::pair<int64_t, int64_t>{ 123456789, 1000000007 }, { 355, 113 }, { 1, 99999999999 }, { -123456789, 1000000007 } }) {
        const auto f = JiroFraction(n, d);
        CHECK((std::to_string(f.first) + "/" + std::to_string(f.second)).size() <= 9 && f.second > 0 && f.first != 0);
    }
    CHECK(JiroRational(1.5) == (std::pair<int64_t, int64_t>{ 3, 2 }));
    CHECK(JiroRational(4.0 / 3.0) == (std::pair<int64_t, int64_t>{ 4, 3 }));
    CHECK(JiroBpm(120) == "120" && JiroBpm(150.5) == "150.5" && JiroBpm(-0.0) == "0");
    CHECK(JiroBpm(123.456789).size() <= 7 && JiroBpm(1.0 / 3.0).size() <= 7);
}
TEST(ChartCheck_FindsMistakes) {
    const auto good = tja::Document::Parse(Lines("TITLE:T\nBPM:120\nWAVE:a.ogg\nOFFSET:0\nCOURSE:Oni\nLEVEL:5\n#START\n1010,\n#END\n"));
    const auto exists = [](const std::string&) { return true; };
    CHECK(chartcheck::Count(chartcheck::Check(good, exists)).Errors == 0);
    // 書き間違えた命令と、無い音源
    const auto bad = tja::Document::Parse(Lines("TITLE:T\nBPM:120\nWAVE:a.ogg\nOFFSET:0\nCOURSE:Oni\nLEVEL:5\n#START\n#BPMCHANGEE 150\n1010,\n#END\n"));
    const auto missing = [](const std::string&) { return false; };
    CHECK(chartcheck::Check(bad, exists).size() > chartcheck::Check(good, exists).size());
    CHECK(chartcheck::Check(good, missing).size() > chartcheck::Check(good, exists).size());
}
TEST(Osu_ConvertsToTja) {
    const std::string osu = "osu file format v14\n\n[General]\nAudioFilename: a.mp3\nMode: 1\n\n[Metadata]\nTitle:T\nArtist:A\nVersion:Oni\n\n[Difficulty]\nOverallDifficulty:5\nSliderMultiplier:1.4\n\n"
        "[TimingPoints]\n0,500,4,1,0,100,1,0\n\n[HitObjects]\n256,192,1000,1,0,0:0:0:0:\n256,192,1500,1,8,0:0:0:0:\n256,192,2000,1,4,0:0:0:0:\n";
    CHECK(osutaiko::FormatVersion(osu) == 14);
    const auto doc = osutaiko::Parse(osu);
    CHECK(doc.has_value());
    if (!doc || doc->Courses.empty()) { return; }
    std::string types;
    for (const auto& measure : doc->Courses[0].Measures) { for (const auto& note : measure.Notes) { types.push_back(note.Type); } }
    CHECK(types == "123");      // ドン・カッ・大きいドン
    CHECK(!osutaiko::Parse("not an osu file"));
}

// ------------------------------------------------------------ 譜面制作の自動保存・曲の一覧
TEST(Autosave_WriteFindRemove) {
    const fs::path dir = TempDir("autosave");
    autosave::Entry e;
    e.Path = fs::absolute(dir / pathtext::FromU8("譜面 🎵") / "a.tja");
    e.SavedAt = 1234567890;
    e.Sjis = true;
    e.Course = 2;
    e.Measure = 7;
    e.Text = "TITLE:T\n\n#START\n1,\n#END\n";
    CHECK(autosave::Write(dir, e));
    const auto found = autosave::Find(dir, e.Path);
    CHECK(found && found->Text == e.Text && found->SavedAt == e.SavedAt && found->Sjis && found->Course == 2 && found->Measure == 7);
    CHECK(!autosave::Find(dir, dir / "other.tja") && autosave::List(dir).size() == 1);
    // 途中で切れたファイルは復元に使わない
    const fs::path file = autosave::FileFor(dir, e.Path);
    const std::string bytes = ReadAll(file);
    WriteAll(file, std::string_view(bytes).substr(0, bytes.size() - 4));
    CHECK(!autosave::Find(dir, e.Path));
    autosave::Remove(dir, e.Path);
    CHECK(!fs::exists(file));
}
TEST(ChartCatalog_Scan) {
    const fs::path dir = TempDir("catalog");
    fs::create_directories(dir / "sub");
    WriteAll(dir / "a.tja", "1");
    WriteAll(dir / "b.OSU", "22");
    WriteAll(dir / "c.txt", "333");
    WriteAll(dir / "sub" / "d.tja", "4444");
    const auto snap = catalog::Scan({ dir, dir / "missing" });
    CHECK(snap.Complete && snap.Entries.size() == 3);
    const auto it = snap.Entries.find(catalog::Key(dir / "sub" / ".." / "sub" / "d.tja"));
    CHECK(it != snap.Entries.end() && it->second.Size == 4);
    CHECK(catalog::IsChart("x.TJA") && catalog::IsArchive("x.Zip") && !catalog::IsChart("x.zip"));
    WriteAll(dir / "a.tja", "12");
    CHECK(!(catalog::Scan({ dir }).Entries == snap.Entries));       // 変わったことが分かる
}

// ------------------------------------------------------------ 通信: 暗号
TEST(Crypto_KnownAnswers) {
    using namespace fasnet::crypto;
    const std::string abc = "abc";
    const auto digest = Sha256::Hash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(abc.data()), abc.size()));
    CHECK(std::vector<uint8_t>(digest.begin(), digest.end()) == Hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    // RFC 7748 6.1
    auto key = [](std::string_view hex) { Key32 k{}; const auto v = Hex(hex); std::copy(v.begin(), v.end(), k.begin()); return k; };
    const Key32 a = key("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    const Key32 b = key("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    CHECK(X25519Base(a) == key("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"));
    CHECK(X25519Base(b) == key("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
    CHECK(X25519(a, X25519Base(b)) == key("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"));
    CHECK(X25519(a, X25519Base(b)) == X25519(b, X25519Base(a)));
}
TEST(Crypto_AeadDetectsTampering) {
    using namespace fasnet::crypto;
    Aead aead;
    Key32 k{};
    for (size_t i = 0; i < k.size(); ++i) { k[i] = (uint8_t)(i * 7 + 1); }
    aead.SetKey(k);
    const uint8_t nonce[12] = { 1, 2, 3 };
    const std::vector<uint8_t> aad = { 9, 8, 7 };
    const std::vector<uint8_t> plain(1000, 0x5A);
    std::vector<uint8_t> data = plain;
    uint8_t tag[AeadTagSize]{};
    aead.Seal(nonce, aad, data, tag);
    CHECK(data != plain);
    std::vector<uint8_t> copy = data;
    CHECK(aead.Open(nonce, aad, copy, tag) && copy == plain);
    copy = data; copy[500] ^= 1;
    CHECK(!aead.Open(nonce, aad, copy, tag));                           // 中身を変えた
    copy = data;
    const std::vector<uint8_t> otheraad = { 9, 8, 6 };
    CHECK(!aead.Open(nonce, otheraad, copy, tag));                      // 付けた情報を変えた
    copy = data;
    const uint8_t othernonce[12] = { 1, 2, 4 };
    CHECK(!aead.Open(othernonce, aad, copy, tag));                      // 順番を変えた
}

// ------------------------------------------------------------ 通信: メッセージ
TEST(Net_MessagesRoundTrip) {
    using namespace fasnet;
    RoomState room;
    room.Phase = RoomPhase::SongSelected;
    room.SongSerial = 42;
    room.Title = "曲";
    room.CourseIndex = 3;
    room.Level = 10;
    room.SongSpeed = 1.5;
    PlayerInfo p;
    p.Id = 7; p.Name = "名前"; p.Title = "称号"; p.IsHost = true; p.State = PlayerState::Failed; p.Score.Score = 999;
    room.Players = { p, PlayerInfo{} };
    RoomState back;
    CHECK(Decode(Encode(room), back));
    CHECK(back.Phase == room.Phase && back.SongSerial == 42 && back.Title == "曲" && back.SongSpeed == 1.5 && back.Players.size() == 2);
    CHECK(back.Players[0].Id == 7 && back.Players[0].Name == "名前" && back.Players[0].IsHost && back.Players[0].State == PlayerState::Failed && back.Players[0].Score.Score == 999);
    // 正しくないデータは読まない
    auto bytes = Encode(room);
    bytes.resize(bytes.size() - 1);
    CHECK(!Decode(bytes, back));
    p.State = (PlayerState)99;
    PlayerInfo badplayer;
    CHECK(!Decode(Encode(p), badplayer));
    room.Players.assign(MaxPlayers + 1, PlayerInfo{});
    CHECK(!Decode(Encode(room), back));
    HitEvent hit;
    hit.Lane = 9;
    HitEvent badhit;
    CHECK(!Decode(Encode(hit), badhit));
    SongInfo info;
    info.ChartSize = 0; info.AudioSize = 10;
    SongInfo badinfo;
    CHECK(!Decode(Encode(info), badinfo));
}
TEST(Net_Text) {
    using namespace fasnet;
    CHECK(SanitizeText("a\x01" "b\n\x7F" "c", 10) == "abc");
    CHECK(SanitizeText("あいう", 4) == "あ" && SanitizeText("あいう", 6) == "あい" && SanitizeText("", 4).empty());     // 文字の途中で切らない
}
TEST(Net_CanStart) {
    using namespace fasnet;
    auto room = [](std::initializer_list<PlayerState> states) {
        RoomState r;
        r.Phase = RoomPhase::SongSelected;
        for (const PlayerState s : states) { PlayerInfo p; p.Id = (uint32_t)r.Players.size() + 1; p.IsHost = r.Players.empty(); p.State = s; r.Players.push_back(p); }
        return r;
    };
    using enum PlayerState;
    CHECK(room({ Ready, Ready }).CanStart());
    CHECK(room({ Ready, Failed }).CanStart());                          // 読み込めなかった人は待たない
    CHECK(!room({ Ready, Loading }).CanStart() && room({ Ready, Loading }).CanStart(true));
    CHECK(!room({ Loading, Ready }).CanStart(true) && !room({ Failed, Ready }).CanStart(true));     // ホストの準備は必要
    RoomState lobby = room({ Ready, Ready });
    lobby.Phase = RoomPhase::Lobby;
    CHECK(!lobby.CanStart(true));
}
TEST(Net_SongTransfer) {
    using namespace fasnet;
    std::vector<uint8_t> chart(10), audio(SongChunkSize + 5);
    for (size_t i = 0; i < chart.size(); ++i) { chart[i] = (uint8_t)i; }
    for (size_t i = 0; i < audio.size(); ++i) { audio[i] = (uint8_t)(i * 31); }
    SongInfo info;
    info.Serial = 7; info.Title = "T"; info.ChartSize = (uint32_t)chart.size(); info.AudioSize = (uint32_t)audio.size();
    const auto chunks = EncodeSongChunks(7, chart, audio);
    CHECK(chunks.size() == 3);
    SongReceiver receiver;
    CHECK(receiver.Begin(info) && !receiver.IsComplete() && !receiver.Take());
    for (const auto& bytes : chunks) {
        SongChunk chunk;
        CHECK(Decode(bytes, chunk) && receiver.Append(chunk));
    }
    CHECK(receiver.IsComplete() && receiver.Received() == receiver.Total());
    const auto song = receiver.Take();
    CHECK(song && song->Serial == 7 && song->Chart == chart && song->Audio == audio);
    // 順番の違うもの・別の曲のもの・多すぎるものは受け付けない
    SongReceiver strict;
    strict.Begin(info);
    SongChunk last, first;
    Decode(chunks[2], last);
    Decode(chunks[0], first);
    CHECK(!strict.Append(last));
    first.Serial = 8;
    CHECK(!strict.Append(first));
    first.Serial = 7;
    CHECK(strict.Append(first) && !strict.Append(first));
}

// ------------------------------------------------------------ サーバーに実際につなぐ
namespace {
    using namespace fasnet;
    struct TestClient {
        Connection Net;
        uint32_t Id = 0;
        RoomState Room;
        std::string RejectReason;
        SongReceiver Incoming;
        uint32_t Received = 0;          // 受け取り終えた曲の通し番号
        int Starts = 0, Hits = 0;
        bool RoomBeforeStart = false;   // 開始の合図より先に、演奏中のルームの状態が届いた

        TestClient(uint16_t port, const char* name, uint32_t version = ProtocolVersion) {
            NetSocket sock;
            sock.Connect(IPAddress("127.0.0.1", port));
            Net.Start(std::move(sock), SessionConfig{});
            Net.Send(Msg::Hello, Hello{ version, name, "" });
        }
        void Pump() {
            std::vector<Connection::Message> messages;
            Net.Poll(messages);
            for (const auto& m : messages) {
                switch (m.Type) {
                case Msg::Welcome: { Welcome w; if (Decode(m.Payload, w)) { Id = w.PlayerId; } break; }
                case Msg::Reject: { Text t; Decode(m.Payload, t); RejectReason = t.Value; break; }
                case Msg::RoomState: { RoomState r; if (Decode(m.Payload, r)) { Room = std::move(r); } break; }
                case Msg::SongBegin: { SongInfo i; if (Decode(m.Payload, i)) { Incoming.Begin(i); } break; }
                case Msg::SongChunk: { SongChunk c; if (Decode(m.Payload, c)) { Incoming.Append(c); } break; }
                case Msg::SongEnd: { U32Value s; if (Decode(m.Payload, s) && Incoming.IsComplete()) { Received = s.Value; } break; }
                case Msg::Start: { ++Starts; const auto* me = Room.Find(Id); RoomBeforeStart = Room.Phase == RoomPhase::Playing && me && me->InPlay(); break; }
                case Msg::Hit: ++Hits; break;
                default: break;
                }
            }
        }
        PlayerState StateOf(uint32_t id) const { const auto* p = Room.Find(id); return p ? p->State : PlayerState::Lobby; }
        void SendSong() {
            SongInfo info;
            info.Title = "T"; info.ChartSize = 1000; info.AudioSize = 300000;
            Net.Send(Msg::SongBegin, info);
            const std::vector<uint8_t> chart(1000, 1), audio(300000, 2);
            for (auto& chunk : EncodeSongChunks(0, chart, audio)) { Net.Send(Msg::SongChunk, std::move(chunk), true); }
            Net.Send(Msg::SongEnd, Encode(U32Value{ 0 }), true);
        }
    };
    std::vector<TestClient*> g_Clients;
    // 条件が成り立つまで待つ (成り立たなければ false)
    bool Wait(const std::function<bool()>& done, int ms = 3000) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < end) {
            for (auto* client : g_Clients) { client->Pump(); }
            if (done()) { return true; }
            std::this_thread::sleep_for(2ms);
        }
        return false;
    }
    // 起きないはずのことが、しばらく待っても起きない
    bool Never(const std::function<bool()>& happened) { return !Wait(happened, 300); }
    std::unique_ptr<TestClient> Join(uint16_t port, const char* name) {
        auto client = std::make_unique<TestClient>(port, name);
        g_Clients.push_back(client.get());
        Wait([&] { return client->Id != 0 && client->Room.Find(client->Id) != nullptr; });
        return client;
    }
    void Leave(std::unique_ptr<TestClient>& client) {
        std::erase(g_Clients, client.get());
        client->Net.Close();
        client.reset();
    }
    struct LocalServer {
        std::unique_ptr<RoomServer> Srv = std::make_unique<RoomServer>();
        uint16_t Port = 0;
        LocalServer() {
            if (Srv->Start()) { Port = Srv->Port(); }
            else { Srv.reset(); }
        }
        ~LocalServer() { g_Clients.clear(); }
    };
}
NETWORK_TEST(Server_JoinAndReject) {
    LocalServer server;
    CHECK(server.Srv != nullptr);
    if (!server.Srv) { return; }
    auto host = Join(server.Port, "H");
    CHECK(host->Id != 0 && host->Room.Players.size() == 1 && host->Room.Players[0].IsHost);
    // 版の違うゲームは、理由を付けて断る
    auto old = std::make_unique<TestClient>(server.Port, "old", ProtocolVersion - 1);
    g_Clients.push_back(old.get());
    CHECK(Wait([&] { return !old->RejectReason.empty(); }) && old->Id == 0);
    CHECK(Wait([&] { return !old->Net.IsAlive(); }, 5000));
    Leave(old);
    // 5 人目は入れない
    auto a = Join(server.Port, "A"), b = Join(server.Port, "B"), c = Join(server.Port, "C");
    CHECK(Wait([&] { return host->Room.Players.size() == MaxPlayers; }));
    auto fifth = std::make_unique<TestClient>(server.Port, "E");
    g_Clients.push_back(fifth.get());
    CHECK(Wait([&] { return !fifth->RejectReason.empty(); }) && fifth->Id == 0);
    Leave(fifth);
    // 名前の変更と、ホストが抜けた時の引き継ぎ
    a->Net.Send(Msg::SetName, Text{ "新しい名前" });
    CHECK(Wait([&] { const auto* p = host->Room.Find(a->Id); return p && p->Name == "新しい名前"; }));
    const uint32_t aid = a->Id;
    Leave(host);
    CHECK(Wait([&] { const auto* p = b->Room.Find(aid); return b->Room.Players.size() == 3 && p && p->IsHost; }));
    a->Net.Send(Msg::TransferHost, U32Value{ c->Id });
    CHECK(Wait([&] { const auto* p = b->Room.Find(c->Id); const auto* q = b->Room.Find(aid); return p && p->IsHost && q && !q->IsHost; }));
}
NETWORK_TEST(Server_TwoRoomsAndLoopbackOnly) {
    // 空いているポートを自分で選ぶので、同じ PC に 2 つあってもぶつからない
    LocalServer one, two;
    CHECK(one.Srv && two.Srv && one.Port != 0 && two.Port != 0 && one.Port != two.Port);
    if (!one.Srv || !two.Srv) { return; }
    auto a = Join(one.Port, "A"), b = Join(two.Port, "B");
    CHECK(a->Room.Players.size() == 1 && b->Room.Players.size() == 1 && b->Room.Players[0].IsHost);
    // ほかの PC からは直接つなげない (この PC の LAN のアドレスで待ち受けていない)
    char name[256]{};
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (gethostname(name, sizeof(name)) == 0 && getaddrinfo(name, nullptr, &hints, &found) == 0) {
        sockaddr_in lan = *reinterpret_cast<const sockaddr_in*>(found->ai_addr);
        freeaddrinfo(found);
        lan.sin_port = htons(one.Port);
        if ((ntohl(lan.sin_addr.s_addr) >> 24) != 127) {
            const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            CHECK(connect(s, reinterpret_cast<const sockaddr*>(&lan), sizeof(lan)) != 0);
            closesocket(s);
        }
    }
}
NETWORK_TEST(Server_PlayWithoutFailedPlayer) {
    LocalServer server;
    if (!server.Srv) { CHECK(false); return; }
    auto h = Join(server.Port, "H"), a = Join(server.Port, "A"), b = Join(server.Port, "B");
    CHECK(Wait([&] { const auto* me = h->Room.Find(h->Id); return h->Room.Players.size() == 3 && me && me->IsHost; }));
    h->SendSong();
    CHECK(Wait([&] { return a->Received != 0 && b->Received != 0; }));
    const uint32_t serial = a->Received;
    CHECK(a->Incoming.Take().has_value());                              // 曲がそのまま届いた
    h->Net.Send(Msg::Ready, U32Value{ serial });
    a->Net.Send(Msg::Ready, U32Value{ serial });
    CHECK(Wait([&] { return h->StateOf(a->Id) == PlayerState::Ready && h->StateOf(h->Id) == PlayerState::Ready; }));
    CHECK(!h->Room.CanStart() && h->Room.CanStart(true));
    h->Net.Send(Msg::StartRequest, U32Value{ 0 });
    CHECK(Never([&] { return h->Starts > 0; }));                        // 読み込み中の人がいる間は、普通には始まらない
    b->Net.Send(Msg::LoadFailed, U32Value{ serial + 9 });
    CHECK(Never([&] { return h->StateOf(b->Id) == PlayerState::Failed; }));     // 前の曲の知らせは無視する
    b->Net.Send(Msg::LoadFailed, U32Value{ serial });
    CHECK(Wait([&] { return h->StateOf(b->Id) == PlayerState::Failed && a->StateOf(b->Id) == PlayerState::Failed; }));     // 全員に見える
    a->Net.Send(Msg::StartRequest, U32Value{ 1 });
    CHECK(Never([&] { return h->Starts > 0; }));                        // ホスト以外は始められない
    h->Net.Send(Msg::StartRequest, U32Value{ 0 });
    CHECK(Wait([&] { return h->Starts == 1 && a->Starts == 1; }));
    CHECK(b->Starts == 0 && b->StateOf(b->Id) == PlayerState::Failed && h->RoomBeforeStart && a->RoomBeforeStart);
    HitEvent hit;
    hit.Lane = 0;
    hit.Score.Score = 5;
    h->Net.Send(Msg::Hit, hit);
    CHECK(Wait([&] { return a->Hits == 1; }) && Never([&] { return b->Hits > 0; }));        // 演奏していない人には送らない
    h->Net.Send(Msg::Finish, ScoreState{});
    CHECK(Never([&] { return h->Room.Phase == RoomPhase::Result; }));
    ScoreState score;
    score.Score = 777;
    a->Net.Send(Msg::Finish, score);
    CHECK(Wait([&] { const auto* p = h->Room.Find(a->Id); return h->Room.Phase == RoomPhase::Result && p && p->Score.Score == 777; }));
    h->Net.Send(Msg::ReturnLobby);
    CHECK(Wait([&] { return b->Room.Phase == RoomPhase::Lobby && b->StateOf(b->Id) == PlayerState::Lobby; }));
}
NETWORK_TEST(Server_StartWithoutWaitingAndKick) {
    LocalServer server;
    if (!server.Srv) { CHECK(false); return; }
    auto h = Join(server.Port, "H"), a = Join(server.Port, "A"), b = Join(server.Port, "B");
    h->SendSong();
    CHECK(Wait([&] { return a->Received != 0 && b->Received != 0; }));
    const uint32_t serial = a->Received;
    h->Net.Send(Msg::StartRequest, U32Value{ 1 });
    CHECK(Never([&] { return h->Starts > 0; }));                        // ホストの準備ができるまでは始まらない
    h->Net.Send(Msg::Ready, U32Value{ serial });
    b->Net.Send(Msg::Ready, U32Value{ serial });
    Wait([&] { return h->StateOf(h->Id) == PlayerState::Ready && h->StateOf(b->Id) == PlayerState::Ready; });
    h->Net.Send(Msg::StartRequest, U32Value{ 1 });
    CHECK(Wait([&] { return h->Starts == 1 && b->Starts == 1 && h->StateOf(a->Id) == PlayerState::Skipped; }) && a->Starts == 0);
    a->Net.Send(Msg::Ready, U32Value{ serial });
    CHECK(Never([&] { return h->StateOf(a->Id) != PlayerState::Skipped; }));     // 始まった後の準備完了では入れない
    // 演奏中にホストが抜けたら、演奏している人がホストになる (先に入った A ではなく)
    const uint32_t bid = b->Id;
    Leave(h);
    CHECK(Wait([&] { const auto* p = a->Room.Find(bid); return p && p->IsHost; }));
    Leave(b);
    CHECK(Wait([&] { return a->Room.Phase == RoomPhase::Lobby && a->Room.Players.size() == 1 && a->Room.Players[0].IsHost; }));     // 演奏する人がいなくなった
    // 退出させる
    auto k = Join(server.Port, "K"), l = Join(server.Port, "L");
    CHECK(Wait([&] { return a->Room.Players.size() == 3; }));
    k->Net.Send(Msg::Kick, U32Value{ l->Id });
    a->Net.Send(Msg::Kick, U32Value{ a->Id });
    a->Net.Send(Msg::Kick, U32Value{ 9999 });
    CHECK(Never([&] { return a->Room.Players.size() != 3; }));          // ホスト以外・自分・いない人は何も起きない
    a->SendSong();
    a->Net.Send(Msg::Kick, U32Value{ k->Id });
    CHECK(Wait([&] { return a->Room.Players.size() == 2 && !k->RejectReason.empty(); }));
    CHECK(Wait([&] { return !k->Net.IsAlive(); }, 6000));
    CHECK(Wait([&] { return l->Received != 0 && l->StateOf(l->Id) == PlayerState::Loading; }));     // 残った人には曲が届く
    auto again = Join(server.Port, "K2");
    CHECK(again->Id != 0 && Wait([&] { return again->Received != 0; }));        // 入り直せて、途中からでも曲を受け取れる
}

// ------------------------------------------------------------ ポートを開けない通り道 (P2P)

namespace {
    // 偽の P2P サービス: 相手ごとに順番どおり届き、送信待ちには上限がある。全員を 1 つのスレッドで進める
    struct FakeP2p {
        struct Packet { std::string From, To; std::vector<uint8_t> Data; };
        struct Link : PacketLink {
            FakeP2p* Net = nullptr;
            std::string Name;
            size_t MaxPacketSize() const override { return 1170; }
            bool Send(const std::string& peer, std::span<const uint8_t> packet) override {
                if (packet.size() > MaxPacketSize()) { Net->TooLarge = true; return false; }
                Net->Most = std::max(Net->Most, Net->Pending[peer] += packet.size());
                if (Net->Queue.size() >= Net->Limit) { Net->Pending[peer] -= packet.size(); ++Net->Full; return false; }
                Net->Queue.push_back({ Name, peer, { packet.begin(), packet.end() } });
                return true;
            }
        };
        std::map<std::string, std::unique_ptr<Link>> Links;
        std::map<std::string, std::unique_ptr<P2pTunnel>> Tunnels;
        std::deque<Packet> Queue;
        bool TooLarge = false;
        int Full = 0;
        std::map<std::string, size_t> Pending;      // 相手ごとの、まだ届いていない量
        size_t Most = 0;
        size_t Limit = 24, PerTurn = 32;            // 送信待ちの上限と、1 回に届く数
        std::atomic_int Streams = 0;        // サーバー側につながっている数
        std::atomic_bool Stop = false, CutA = false;
        std::thread Thread;

        P2pTunnel& Add(const std::string& name) {
            auto& link = Links[name] = std::make_unique<Link>();
            link->Net = this;
            link->Name = name;
            return *(Tunnels[name] = std::make_unique<P2pTunnel>(*link));
        }
        void Run() {
            Thread = std::thread([this] {
                while (!Stop) {
                    bool moved = false;
                    for (auto& [name, tunnel] : Tunnels) { moved |= tunnel->Pump(); }
                    for (size_t n = std::min(Queue.size(), PerTurn); n > 0; --n) {
                        const Packet packet = std::move(Queue.front());
                        Queue.pop_front();
                        Pending[packet.To] -= packet.Data.size();
                        if (const auto it = Tunnels.find(packet.To); it != Tunnels.end()) { it->second->OnPacket(packet.From, packet.Data); }
                        moved = true;
                    }
                    if (CutA.exchange(false)) { Tunnels["host"]->OnDisconnected("a"); }
                    Streams = (int)Tunnels["host"]->StreamCount();
                    if (!moved) { std::this_thread::sleep_for(1ms); }
                }
            });
        }
        ~FakeP2p() { Stop = true; if (Thread.joinable()) { Thread.join(); } }
    };
}
NETWORK_TEST(P2p_PlayThroughTunnel) {
    LocalServer server;
    if (!server.Srv) { CHECK(false); return; }
    FakeP2p net;
    net.Add("host").Serve(server.Port);
    const uint16_t pa = net.Add("a").Listen("host"), pb = net.Add("b").Listen("host");
    CHECK(pa != 0 && pb != 0);
    net.Run();
    // ホストは直接、ほかの 2 人は通り道から入る
    auto h = Join(server.Port, "H"), a = Join(pa, "A"), b = Join(pb, "B");
    CHECK(Wait([&] { return h->Room.Players.size() == 3; }) && net.Streams == 2);
    // 送信待ちの上限より大きい曲が、欠けずに両方へ届く
    h->SendSong();
    CHECK(Wait([&] { return a->Received != 0 && b->Received != 0; }, 10000));
    CHECK(a->Incoming.Take().has_value() && b->Incoming.Take().has_value() && net.Full > 0);
    // 通り道の側からも送れる
    a->Net.Send(Msg::SetName, Text{ "名前" });
    CHECK(Wait([&] { const auto* p = b->Room.Find(a->Id); return p && p->Name == "名前"; }));
    // 抜けたら相手側にも伝わり、同じ相手がもう一度入れる
    const uint32_t oldid = b->Id;
    Leave(b);
    CHECK(Wait([&] { return h->Room.Players.size() == 2 && net.Streams == 1; }));
    b = Join(pb, "B2");
    CHECK(b->Id != 0 && b->Id != oldid && Wait([&] { return h->Room.Players.size() == 3; }));
    // P2P の接続が切れた人は退出になる
    const uint32_t aid = a->Id;
    net.CutA = true;
    CHECK(Wait([&] { return h->Room.Find(aid) == nullptr && h->Room.Players.size() == 2; }));
    Leave(b);
    Leave(h);
    net.Stop = true;
    net.Thread.join();
    CHECK(!net.TooLarge);
}
NETWORK_TEST(P2p_WindowKeepsSmallMessagesFast) {
    // P2P サービスが際限なく預かっても、通り道の側で送りすぎない
    LocalServer server;
    if (!server.Srv) { CHECK(false); return; }
    FakeP2p net;
    net.Limit = SIZE_MAX;
    net.PerTurn = 4;
    net.Add("host").Serve(server.Port);
    const uint16_t port = net.Add("a").Listen("host");
    net.Run();
    auto h = Join(server.Port, "H"), a = Join(port, "A");
    CHECK(h->Id != 0 && a->Id != 0);
    h->SendSong();
    CHECK(Wait([&] { return a->Received != 0; }, 10000) && a->Incoming.Take().has_value());
    Leave(a);
    Leave(h);
    net.Stop = true;
    net.Thread.join();
    CHECK(net.Most > P2pTunnel::WindowBytes / 2 && net.Most < P2pTunnel::WindowBytes + 8 * 1024 && net.Full == 0);
}
TEST(RoomCode_Normalize) {
    CHECK(NormalizeRoomCode("ABCD-EFGH") == "ABCDEFGH" && NormalizeRoomCode(" abcd efgh\n") == "ABCDEFGH");
    CHECK(NormalizeRoomCode("ａｂｃｄ－ＥＦＧ２") == "ABCDEFG2");
    CHECK(NormalizeRoomCode("ABCDEFG").empty() && NormalizeRoomCode("ABCDEFGHJ").empty() && NormalizeRoomCode("").empty());
    CHECK(NormalizeRoomCode("ABCDEFG0").empty() && NormalizeRoomCode("ABCDEFGI").empty() && NormalizeRoomCode("あいう").empty() && NormalizeRoomCode("ABCDEFG\xEF").empty());
    CHECK(NormalizeRoomCode("192.168.0.2:8080").empty() && FormatRoomCode("ABCDEFGH") == "ABCD-EFGH" && RoomCodeChars.size() == 32);
}
NETWORK_TEST(P2p_RejectAndNoServer) {
    LocalServer server;
    if (!server.Srv) { CHECK(false); return; }
    FakeP2p net;
    net.Add("host").Serve(server.Port);
    const uint16_t port = net.Add("a").Listen("host");
    const uint16_t nowhere = net.Add("b").Listen("nobody");
    net.Run();
    // サーバーがすぐに切っても、断られた理由は届く
    auto old = std::make_unique<TestClient>(port, "old", ProtocolVersion - 1);
    g_Clients.push_back(old.get());
    CHECK(Wait([&] { return !old->RejectReason.empty(); }) && Wait([&] { return !old->Net.IsAlive() && net.Streams == 0; }, 5000));
    // 相手がいない時は、入れないだけで止まらない
    auto lost = std::make_unique<TestClient>(nowhere, "lost");
    g_Clients.push_back(lost.get());
    CHECK(Never([&] { return lost->Id != 0; }));
    Leave(lost);
    Leave(old);
    // サーバーが止まったら、参加者側の接続も閉じる
    auto a = Join(port, "A");
    CHECK(a->Id != 0);
    server.Srv->Stop();
    CHECK(Wait([&] { return !a->Net.IsAlive(); }, 5000));
    Leave(a);
}

// ------------------------------------------------------------ 実行
int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::string filter;
    bool network = true;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--no-network") { network = false; }
        else { filter = argv[i]; }
    }
    std::error_code ec;
    g_Temp = fs::temp_directory_path(ec) / ("fas-unittests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(g_Temp, ec);
    int ran = 0, failedtests = 0;
    for (const auto& test : Tests()) {
        if ((!filter.empty() && std::string_view(test.Name).find(filter) == std::string_view::npos) || (test.Network && !network)) { continue; }
        const int before = g_Failed;
        ++ran;
        try { test.Run(); }
        catch (const std::exception& e) { ++g_Failed; std::printf("    FAIL exception: %s\n", e.what()); }
        catch (...) { ++g_Failed; std::printf("    FAIL unknown exception\n"); }
        g_Clients.clear();
        std::printf("%s %s\n", g_Failed == before ? "ok  " : "FAIL", test.Name);
        std::fflush(stdout);
        failedtests += g_Failed != before;
    }
    fs::remove_all(g_Temp, ec);
    std::printf("\n%d tests, %d checks, %d failed\n", ran, g_Checks, failedtests);
    return failedtests == 0 && ran > 0 ? 0 : 1;
}
