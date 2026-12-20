#pragma once
// 譜面チェック: tja::Document を調べ、ゲームや太鼓さん次郎で思った通りに動かない所を一覧にする (譜面は書き換えない)。
// 判定はゲームの読み込み (Scenes/Loading.cpp) に合わせる。ギミックでわざと書く形 (負の BPM・拍子 0 に近い小節など) は指摘しない。
#include "TjaDocument.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace chartcheck {
    enum class Level { Error, Warning, Info };
    struct Issue {
        Level Severity = Level::Warning;
        int Course = -1;            // -1: 譜面全体 (ヘッダー)
        int Measure = -1;           // -1: コースのヘッダー
        int64_t Num = 0, Den = 1;
        std::string Text;
    };
    struct Summary { int Errors = 0, Warnings = 0, Infos = 0; };
    inline Summary Count(const std::vector<Issue>& issues) {
        Summary s;
        for (const auto& i : issues) { ++(i.Severity == Level::Error ? s.Errors : i.Severity == Level::Warning ? s.Warnings : s.Infos); }
        return s;
    }

    namespace detail {
        struct Number { double Value = 0; bool Clean = false; };     // Clean: 数値の後ろに余計な文字が無い
        inline std::optional<Number> ParseNumber(std::string_view text) {
            const std::string s(tja::Trim(text));
            if (s.empty()) { return std::nullopt; }
            char* end = nullptr;
            const double v = std::strtod(s.c_str(), &end);
            if (end == s.c_str() || !std::isfinite(v)) { return std::nullopt; }
            return Number{ v, *end == '\0' };
        }
        inline std::vector<std::string> Split(std::string_view text, char del) {
            std::vector<std::string> out;
            for (size_t at = 0;;) {
                const size_t end = text.find(del, at);
                out.emplace_back(tja::Trim(text.substr(at, end == std::string_view::npos ? end : end - at)));
                if (end == std::string_view::npos) { return out; }
                at = end + 1;
            }
        }
        inline std::string Upper(std::string_view text) {
            std::string out(text);
            for (char& c : out) { if (c >= 'a' && c <= 'z') { c = (char)(c - 'a' + 'A'); } }
            return out;
        }
        // 1 文字の違い・抜け・余分・入れ替わりを 1 とする距離 (書き間違いの候補を探す)
        inline int Distance(std::string_view a, std::string_view b) {
            std::vector<std::vector<int>> d(a.size() + 1, std::vector<int>(b.size() + 1));
            for (size_t i = 0; i <= a.size(); ++i) { d[i][0] = (int)i; }
            for (size_t j = 0; j <= b.size(); ++j) { d[0][j] = (int)j; }
            for (size_t i = 1; i <= a.size(); ++i) {
                for (size_t j = 1; j <= b.size(); ++j) {
                    d[i][j] = std::min({ d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + (a[i - 1] != b[j - 1]) });
                    if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) { d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1); }
                }
            }
            return d[a.size()][b.size()];
        }
        inline constexpr std::array<std::string_view, 17> Commands = {
            "#GOGOSTART", "#GOGOEND", "#BARLINEON", "#BARLINEOFF", "#BPMCHANGE", "#MEASURE", "#SCROLL", "#DELAY", "#SECTION",
            "#LEVELHOLD", "#BRANCHSTART", "#BRANCHEND", "#NEXTSONG", "#HBSCROLL", "#BMSCROLL", "#START", "#END",
        };
        // 同じ種類の指摘は、コースごとに先頭の数か所だけ並べて残りは数だけにする
        class Reporter {
        public:
            static constexpr int MaxSame = 3;
            std::vector<Issue> Out;
            void Add(Level level, int course, int measure, int64_t num, int64_t den, std::string kind, std::string text) {
                auto& group = Groups[{ course, std::move(kind) }];
                if (++group.Count <= MaxSame) { group.Last = Out.size(); Out.push_back({ level, course, measure, num, den, std::move(text) }); }
            }
            std::vector<Issue> Finish() {
                for (const auto& [key, group] : Groups) {
                    if (group.Count > MaxSame) { Out[group.Last].Text += " (同じ指摘がほかに " + std::to_string(group.Count - MaxSame) + " か所)"; }
                }
                std::ranges::stable_sort(Out, [](const Issue& a, const Issue& b) {
                    if (a.Severity != b.Severity) { return a.Severity < b.Severity; }
                    if (a.Course != b.Course) { return a.Course < b.Course; }
                    if (a.Measure != b.Measure) { return a.Measure < b.Measure; }
                    return tja::ComparePos(a.Num, a.Den, b.Num, b.Den) < 0;
                });
                return std::move(Out);
            }
        private:
            struct Group { int Count = 0; size_t Last = 0; };
            std::map<std::pair<int, std::string>, Group> Groups;
        };
        inline bool Differs(double a, double b) { return std::abs(a - b) > 1e-4 * std::max(std::abs(a), std::abs(b)); }
    }

    // exists: 譜面からの相対パスのファイルがあるか (空なら確かめない)
    inline std::vector<Issue> Check(const tja::Document& doc, const std::function<bool(const std::string&)>& exists = {}) {
        using namespace detail;
        using tja::Document;
        Reporter report;
        auto header = [&](Level level, int course, std::string kind, std::string text) { report.Add(level, course, -1, 0, 1, std::move(kind), std::move(text)); };
        const bool dan = std::ranges::any_of(doc.Courses, [](const tja::Course& c) {
            const std::string name = Upper(Document::GetValue(c.Header, "COURSE"));
            return name == "DAN" || name == "6" || name == "TOWER" || name == "5";
        });

        // ---- ヘッダー ----
        if (Document::GetValue(doc.Header, "TITLE").empty()) { header(Level::Warning, -1, "title", "TITLE (曲名) がありません"); }
        {
            const std::string text = Document::GetValue(doc.Header, "BPM");
            const auto bpm = ParseNumber(text);
            if (text.empty()) { header(Level::Error, -1, "bpm", "BPM がありません"); }
            else if (!bpm || bpm->Value == 0) { header(Level::Error, -1, "bpm", "BPM を読めません: " + text); }
        }
        for (const char* key : { "OFFSET", "DEMOSTART", "SONGVOL", "SEVOL", "MOVIEOFFSET" }) {
            std::string text = Document::GetValue(doc.Header, key);
            text = std::string(tja::Trim(std::string_view(text).substr(0, text.find("//"))));
            if (text.empty()) { continue; }
            const auto value = ParseNumber(text);
            if (!value || !value->Clean) { header(Level::Warning, -1, key, std::string(key) + " の値が数値ではありません: " + text); }
        }
        if (const std::string wave = Document::GetValue(doc.Header, "WAVE"); wave.empty()) {
            if (!dan) { header(Level::Warning, -1, "wave", "WAVE (音源) が指定されていません"); }
        }
        else if (exists && !exists(wave)) { header(Level::Error, -1, "wave", "WAVE の音源が見つかりません: " + wave); }
        if (const std::string movie = Document::GetValue(doc.Header, "BGMOVIE"); !movie.empty() && exists && !exists(movie)) {
            header(Level::Warning, -1, "movie", "BGMOVIE の動画が見つかりません: " + movie);
        }
        if (doc.Courses.empty()) { header(Level::Error, -1, "course", "コースがありません"); }

        // ---- コース ----
        std::set<std::string> names;
        for (int ci = 0; ci < (int)doc.Courses.size(); ++ci) {
            const tja::Course& course = doc.Courses[(size_t)ci];
            const std::string rawname = Document::GetValue(course.Header, "COURSE");
            std::string name = Upper(rawname.empty() ? "ONI" : rawname);
            static const std::map<std::string, std::string> aliases = {
                { "0", "EASY" }, { "1", "NORMAL" }, { "2", "HARD" }, { "3", "ONI" }, { "4", "EDIT" }, { "URA", "EDIT" }, { "5", "TOWER" }, { "6", "DAN" } };
            if (const auto it = aliases.find(name); it != aliases.end()) { name = it->second; }
            if (std::ranges::none_of(aliases, [&](const auto& a) { return a.second == name; })) { header(Level::Warning, ci, "coursename", "COURSE の値が分かりません: " + rawname); }
            if (!names.insert(name + "/" + std::string(tja::Trim(course.StartLine))).second) { header(Level::Warning, ci, "coursedup", "同じコースが 2 つあります: " + name); }
            const bool special = name == "DAN" || name == "TOWER";
            if (const std::string level = Document::GetValue(course.Header, "LEVEL"); level.empty()) { header(Level::Warning, ci, "level", "LEVEL がありません"); }
            else if (const auto value = ParseNumber(level); !value || value->Value < 0) { header(Level::Warning, ci, "level", "LEVEL の値が数値ではありません: " + level); }

            // 連打・ゴーゴーの状態。分岐の #N / #E / #M は、どれも分岐の頭の状態から始まる
            struct State { char Roll = 0; int RollMeasure = 0; int64_t RollNum = 0, RollDen = 1; bool RollReported = false; bool Gogo = false; int GogoMeasure = 0; int64_t GogoNum = 0, GogoDen = 1; };
            State state, branchState;
            bool inBranch = false;
            int branchMeasure = 0;
            std::map<char, int> sections;           // 今の分岐の、#N / #E / #M ごとの小節の数
            char section = 0;
            int hits = 0, balloons = 0;

            auto endBranch = [&] {
                if (!inBranch) { return; }
                inBranch = false;
                std::string missing;
                for (char k : { 'N', 'E', 'M' }) { if (!sections.contains(k)) { missing += std::string(missing.empty() ? "" : "・") + "#" + k; } }
                if (!missing.empty()) { report.Add(Level::Warning, ci, branchMeasure, 0, 1, "branchmissing", "分岐に " + missing + " がありません"); }
                int low = 1 << 30, high = 0;
                for (const auto& [k, n] : sections) { low = std::min(low, n); high = std::max(high, n); }
                if (sections.size() > 1 && low != high) {
                    std::string counts;
                    for (char k : { 'N', 'E', 'M' }) { if (sections.contains(k)) { counts += std::string(counts.empty() ? "" : " / ") + "#" + k + " " + std::to_string(sections[k]); } }
                    report.Add(Level::Warning, ci, branchMeasure, 0, 1, "branchcount", "分岐ごとの小節の数が違います (" + counts + ")");
                }
                section = 0;
            };
            auto closeRoll = [&](const char* reason) {
                if (state.Roll && !state.RollReported) {
                    report.Add(Level::Warning, ci, state.RollMeasure, state.RollNum, state.RollDen, "rollopen", std::string(state.Roll == '7' ? "風船" : state.Roll == '9' ? "くすだま" : "連打") + "に終わりの 8 がありません (" + reason + ")");
                    state.RollReported = true;
                }
            };
            auto command = [&](int mi, const tja::Command& c) {
                std::string_view line = tja::Trim(c.Text);
                if (const size_t comment = line.find("//"); comment != std::string_view::npos) { line = tja::Trim(line.substr(0, comment)); }
                if (line.empty()) { return; }
                auto add = [&](Level level, std::string kind, std::string text) { report.Add(level, ci, mi, c.Num, c.Den, std::move(kind), std::move(text)); };
                if (line.front() != '#') { add(Level::Warning, "stray", "命令でも音符でもない行があります: " + std::string(line.substr(0, 40))); return; }
                size_t length = 1;
                while (length < line.size() && std::isalpha((unsigned char)line[length])) { ++length; }
                const std::string written(line.substr(0, length)), key = Upper(written);
                const std::string_view rest = line.substr(length), arg = tja::Trim(rest);
                const bool branchKey = key == "#N" || key == "#E" || key == "#M";
                if (!branchKey && std::ranges::find(Commands, std::string_view(key)) == Commands.end()) {
                    std::string_view best;
                    int distance = 3;
                    if (key.size() >= 5) { for (const auto k : Commands) { if (const int d = Distance(key, k); d < distance) { distance = d; best = k; } } }
                    // 命令の後ろに余分な文字が付いたもの (#GOGOENDP など) は、ゲームでは元の命令として読まれる
                    const auto prefix = std::ranges::find_if(Commands, [&](std::string_view k) { return key.starts_with(k); });
                    if (prefix != Commands.end()) { add(Level::Warning, "typo", "命令の後ろに余分な文字があります: " + written + " (" + std::string(*prefix) + " として読まれます)"); }
                    else if (!best.empty()) { add(Level::Error, "typo", "命令の書き間違いのようです: " + written + " → " + std::string(best)); }
                    else { add(Level::Info, "unknown" + key, "このゲームでは使われない命令です: " + written); }
                    return;
                }
                if (written != key) { add(Level::Error, "case", "命令は大文字で書かないと読まれません: " + written); }
                // 数値を 1 つ取る命令。次郎は命令名の後の limit 文字 (空白を含む) までしか読まない
                auto number = [&](size_t limit, bool zero) {
                    const auto value = ParseNumber(arg);
                    if (!value) { add(Level::Error, key, key + (arg.empty() ? " の値がありません" : " の値を読めません: " + std::string(arg))); return; }
                    if (!zero && value->Value == 0) { add(Level::Error, key, key + " の値は 0 にできません"); return; }
                    if (!value->Clean) { add(Level::Warning, key, key + " の数値の後ろに余分な文字があります: " + std::string(arg)); return; }
                    const auto jiro = ParseNumber(rest.substr(0, limit));
                    // #DELAY は 1ms 未満を切り捨てて使うので、ミリ秒で比べる
                    const bool same = jiro && (key == "#DELAY" ? std::trunc(jiro->Value * 1000) == std::trunc(value->Value * 1000) : !Differs(jiro->Value, value->Value));
                    if (!same) {
                        add(Level::Warning, key + "jiro", "[次郎] " + key + " の値が長く、途中までしか読まれません: " + std::string(arg));
                    }
                };
                if (key == "#BPMCHANGE") { number(8, false); }
                else if (key == "#DELAY") { number(10, true); }
                else if (key == "#SCROLL") { if (arg.find('i') == std::string_view::npos) { number(8, true); } }
                else if (key == "#MEASURE") {
                    const size_t slash = arg.find('/');
                    const auto a = ParseNumber(arg.substr(0, slash));
                    const auto b = slash == std::string_view::npos ? std::nullopt : ParseNumber(arg.substr(slash + 1));
                    if (!a || !b || b->Value == 0) { add(Level::Error, key, "#MEASURE は「4/4」の形で書いてください: " + std::string(arg)); return; }
                    const std::string_view head = rest.substr(0, 10);
                    const size_t cut = head.find('/');
                    const auto ja = ParseNumber(head.substr(0, cut));
                    const auto jb = cut == std::string_view::npos ? std::nullopt : ParseNumber(head.substr(cut + 1));
                    if (!ja || !jb || std::trunc(jb->Value) == 0 || Differs(ja->Value / std::trunc(jb->Value), a->Value / b->Value)) {
                        add(Level::Warning, key + "jiro", "[次郎] #MEASURE の値が長い (または分母が小数) ため、正しく読まれません: " + std::string(arg));
                    }
                    else if (c.Num != 0) { add(Level::Info, key + "mid", "[次郎] 小節の途中の #MEASURE は、次郎では次の小節から効きます"); }
                }
                else if (key == "#GOGOSTART") {
                    if (state.Gogo) { add(Level::Warning, "gogotwice", "ゴーゴータイムの途中に #GOGOSTART があります"); }
                    state.Gogo = true; state.GogoMeasure = mi; state.GogoNum = c.Num; state.GogoDen = c.Den;
                }
                else if (key == "#GOGOEND") {
                    if (!state.Gogo) { add(Level::Warning, "gogoend", "#GOGOSTART の無い #GOGOEND があります"); }
                    state.Gogo = false;
                }
                else if (key == "#HBSCROLL" || key == "#BMSCROLL") { add(Level::Warning, "scrolltype", key + " は #START より前に書かないと効きません"); }
                else if (key == "#NEXTSONG") { if (!special) { add(Level::Warning, "nextsong", "#NEXTSONG は段位 (COURSE:Dan) だけで使えます"); } closeRoll("曲の切り替わり"); state = {}; }
                else if (key == "#BRANCHSTART") {
                    endBranch();
                    const auto args = Split(arg, ',');
                    if (args.size() < 3 || !ParseNumber(args[1]) || !ParseNumber(args[2])) { add(Level::Error, "branchstart", "#BRANCHSTART は「p,80,90」の形で書いてください: " + std::string(arg)); }
                    if (c.Num != 0) { add(Level::Warning, "branchmid", "小節の途中に #BRANCHSTART があります (小節の頭に置いてください)"); }
                    inBranch = true; branchMeasure = mi; sections.clear(); section = 0; branchState = state;
                }
                else if (key == "#BRANCHEND") {
                    if (!inBranch) { add(Level::Warning, "branchend", "#BRANCHSTART の無い #BRANCHEND があります"); }
                    endBranch();
                }
                else if (branchKey) {
                    if (!inBranch) { add(Level::Error, "branchkey", "#BRANCHSTART の無い " + key + " があります"); return; }
                    if (section) { closeRoll("分岐の終わり"); }
                    state = branchState;
                    section = key[1];
                    sections[section] = 0;
                }
            };
            auto note = [&](int mi, const tja::Note& n) {
                if (n.Type < '0' || n.Type > '9') {
                    report.Add(Level::Error, ci, mi, n.Num, n.Den, "badnote", std::string("音符に使えない文字があります: ") + ((unsigned char)n.Type < 0x80 ? std::string(1, n.Type) : std::string("全角などの文字")));
                    return;
                }
                if (n.Type >= '1' && n.Type <= '4') {
                    ++hits;
                    if (state.Roll) { closeRoll("途中に別の音符があります"); }
                }
                else if (n.Type == '8') {
                    if (!state.Roll) { report.Add(Level::Warning, ci, mi, n.Num, n.Den, "rollend", "連打の始まりが無い 8 があります"); }
                    state.Roll = 0;
                }
                else {
                    ++hits;
                    if (n.Type == '7' || n.Type == '9') { ++balloons; }
                    if (state.Roll == n.Type) { return; }       // 同じ種類の続き (5555… など) は 1 つの連打として読まれる
                    if (state.Roll) { closeRoll("途中に別の連打があります"); }
                    state.Roll = n.Type; state.RollMeasure = mi; state.RollNum = n.Num; state.RollDen = n.Den; state.RollReported = false;
                }
            };
            for (int mi = 0; mi < (int)course.Measures.size(); ++mi) {
                const auto& m = course.Measures[(size_t)mi];
                size_t ni = 0;
                for (const auto& c : m.Commands) {
                    for (; ni < m.Notes.size() && tja::ComparePos(m.Notes[ni].Num, m.Notes[ni].Den, c.Num, c.Den) < 0; ++ni) { note(mi, m.Notes[ni]); }
                    command(mi, c);
                }
                for (; ni < m.Notes.size(); ++ni) { note(mi, m.Notes[ni]); }
                if (inBranch && section) { ++sections[section]; }
            }
            const int last = std::max((int)course.Measures.size() - 1, 0);
            for (const auto& t : course.Trailing) { command(last, { 1, 1, t }); }
            endBranch();
            closeRoll("譜面の終わり");
            if (state.Gogo) { report.Add(Level::Warning, ci, state.GogoMeasure, state.GogoNum, state.GogoDen, "gogoopen", "ゴーゴータイムに終わりの #GOGOEND がありません"); }
            if (hits == 0) { header(Level::Warning, ci, "empty", "音符がありません"); }

            // ---- 風船の打数 ----
            std::vector<std::string> counts = Split(Document::GetValue(course.Header, "BALLOON"), ',');
            while (!counts.empty() && counts.back().empty()) { counts.pop_back(); }
            for (size_t i = 0; i < counts.size() && (int)i < balloons; ++i) {
                const auto value = ParseNumber(counts[i]);
                if (!value || value->Value < 1 || value->Value != std::floor(value->Value)) {
                    header(Level::Error, ci, "balloonvalue", "BALLOON の " + std::to_string(i + 1) + " 番目の打数が正しくありません: " + (counts[i].empty() ? "(空)" : counts[i]));
                }
            }
            if ((int)counts.size() < balloons) {
                header(Level::Warning, ci, "balloon", "風船が " + std::to_string(balloons) + " 個ありますが、BALLOON の打数は " + std::to_string(counts.size()) + " 個です (足りない分は 5 打になります)");
            }
            else if ((int)counts.size() > balloons) {
                header(Level::Info, ci, "balloon", "BALLOON の打数が " + std::to_string(counts.size() - balloons) + " 個余っています (風船は " + std::to_string(balloons) + " 個)");
            }
        }
        try { (void)doc.Write(); }
        catch (const std::exception& e) { header(Level::Error, -1, "write", std::string("この譜面は保存できません: ") + e.what()); }
        return report.Finish();
    }
}
