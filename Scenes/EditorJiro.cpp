// 譜面制作: 次郎ずれ補正と、コマ送り・痙攣 (範囲の作り直し)
#include "../Game.hpp"
#include "../Library/JiroNumber.hpp"

bool Game::EditorToRational(const EditorFrac& f, int64_t& num, int64_t& den) {
    double n = f.Num, d = f.Den;
    for (int i = 0; i < 6 && (std::abs(n - std::round(n)) > 1e-9 || std::abs(d - std::round(d)) > 1e-9); ++i) { n *= 10; d *= 10; }
    num = (int64_t)std::llround(n); den = (int64_t)std::llround(d);
    if (den < 0) { num = -num; den = -den; }
    if (num <= 0 || den <= 0) { return false; }
    tja::Reduce(num, den);
    return true;
}

auto Game::EditorJiroMeasureMaps(bool truncate, double* originOut, std::vector<std::vector<double>>* commandTimes) -> std::vector<EditorTimeline::Measure> {
    std::vector<EditorTimeline::Measure> out;
    // truncate = false: 次郎と同じ読み方 (決まった文字数・小節の途中の #MEASURE は次の小節から) のまま、ミリ秒の切り捨てだけをしない「本来の時刻」
    auto trunc = [truncate](double v) { return truncate ? JiroTrunc(v) : v; };
    const auto* course = EditorCourse();
    if (course == nullptr) { return out; }
    double bpm = 120;
    if (const auto v = tja::Document::GetValue(Editor.Doc.Header, "BPM"); !v.empty() && std::atof(v.c_str()) != 0) { bpm = std::atof(v.c_str()); }
    double ratio = 1, pending = 0;
    bool hasPending = false;
    // ゲームの次郎形式の読み込み (Loading.cpp の JiroClock) と同じ計算:
    //   小節の頭 = 直前の #BPMCHANGE の時刻 + (その小節の残りの拍の長さを切り捨て) + (その後の小節の拍の長さの合計を切り捨て) + その後の #DELAY
    //   位置 = 小節の頭 (同じ小節に #BPMCHANGE があればその時刻) + (位置までの長さを切り捨て) + 小節の中の #DELAY
    double evTime = 0, evPos = 0, evRemain = 0, after = 0, totalDelay = 0, measureStart = 0, measureDelay = 0, next = 0;
    bool evHere = true;
    // ゲームと同じく、譜面の始まりの絶対時刻 (曲の始まりからのミリ秒) から計算する: 始まりの 1ms 未満の切り捨てと、
    // 0 より前の時刻を 0 に詰める所をゲームとそろえ、最後に譜面の時刻 (始まり = 0) に直す
    double origin = 0;
    {
        const double offset = std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str());
        origin = 240.0 / bpm > -offset ? 240000.0 / bpm : offset * -1000.0 - Config.SongOffset;
        origin = std::max(0.0, origin + Config.ChartOffset);
        evTime = next = std::max(0.0, trunc(origin));
        if (originOut != nullptr) { *originOut = origin; }
    }
    // 次郎は命令名の後の決まった文字数 (#BPMCHANGE は 8、#MEASURE・#DELAY は 10) を sscanf で読み、読めなければ前に読んだ値のまま
    double scanValue = 0;
    long scanDen = 1;
    auto jiroArg = [](const std::string& text, size_t key, size_t n) {
        return text.size() <= key ? std::string() : std::string(tja::Trim(std::string_view(text).substr(key, n)));
    };
    auto scanDouble = [&](const std::string& arg) {
        char* end = nullptr;
        const double v = std::strtod(arg.c_str(), &end);
        if (end != arg.c_str()) { scanValue = v; }
        return scanValue;
    };
    auto scanMeasure = [&](const std::string& arg) {
        char* end = nullptr;
        const double v = std::strtod(arg.c_str(), &end);
        if (end != arg.c_str()) {
            scanValue = v;
            if (*end == '/') { char* end2 = nullptr; const long d = std::strtol(end + 1, &end2, 10); if (end2 != end + 1) { scanDen = d; } }
        }
        return scanDen != 0 ? scanValue / (double)scanDen : std::numeric_limits<double>::infinity();
    };
    if (commandTimes != nullptr) {
        commandTimes->assign(course->Measures.size(), {});
        for (size_t i = 0; i < course->Measures.size(); ++i) { (*commandTimes)[i].assign(course->Measures[i].Commands.size(), 0.0); }
    }
    for (const auto& m : course->Measures) {
        if (hasPending) { ratio = pending; hasPending = false; }
        for (const auto& c : m.Commands) {
            if (c.Num == 0 && tja::StartsWithKey(c.Text, "#MEASURE")) {
                if (const double v = scanMeasure(jiroArg(c.Text, 8, 10)); std::isfinite(v)) { ratio = v; }
            }
        }
        measureStart = next;
        measureDelay = 0;
        auto posTime = [&](double p) {
            const double beat = 60000.0 / bpm;
            const double base = evHere ? trunc(beat * 4.0 * ratio * (p - evPos)) + evTime : trunc(beat * 4.0 * ratio * p) + measureStart;
            return std::max(0.0, base + measureDelay);
        };
        // 命令と音符の位置を順に (同じ位置では命令が先)
        std::vector<double> positions;
        for (const auto& n : m.Notes) { positions.push_back(std::min(1.0, (double)n.Num / std::max<int64_t>(n.Den, 1))); }
        EditorTimeline::Measure map;
        map.Map.push_back({ 0, posTime(0) });
        size_t ci = 0;
        std::ranges::sort(positions);
        auto runCommands = [&](double upto, bool inclusive) {
            for (; ci < m.Commands.size(); ++ci) {
                const auto& c = m.Commands[ci];
                const double p = std::min(1.0, (double)c.Num / std::max<int64_t>(c.Den, 1));
                if (inclusive ? p > upto + 1e-12 : p >= upto - 1e-12) { break; }
                if (commandTimes != nullptr) { (*commandTimes)[out.size()][ci] = posTime(p) - origin; }
                map.Map.push_back({ p, posTime(p) });
                if (tja::StartsWithKey(c.Text, "#BPMCHANGE")) {
                    double v = scanDouble(jiroArg(c.Text, 10, 8));
                    if (v == 0 || !std::isfinite(v)) { v = bpm; }
                    evTime = posTime(p); bpm = v; evPos = p; evHere = true; after = 0; measureDelay = 0; totalDelay = 0;
                }
                else if (tja::StartsWithKey(c.Text, "#DELAY")) {
                    const double d = trunc(scanDouble(jiroArg(c.Text, 6, 10)) * 1000.0);
                    if (std::isfinite(d) && std::abs(d) <= 2e9) { measureDelay += d; totalDelay += d; }
                }
                else if (c.Num != 0 && tja::StartsWithKey(c.Text, "#MEASURE")) {
                    if (const double v = scanMeasure(jiroArg(c.Text, 8, 10)); std::isfinite(v)) { pending = v; hasPending = true; }
                }
                map.Map.push_back({ p, posTime(p) });
            }
        };
        for (double p : positions) {
            runCommands(p, true);
            if (map.Map.back().first != p || map.Map.back().second != posTime(p)) { map.Map.push_back({ p, posTime(p) }); }
        }
        runCommands(1.0, true);
        if (evHere) { evRemain = (1.0 - evPos) * 4.0 * ratio; after = 0; evHere = false; }
        else { after += 4.0 * ratio; }
        const double beat = 60000.0 / bpm;
        next = std::max(0.0, evTime + trunc(beat * evRemain) + trunc(beat * after) + totalDelay);
        map.Map.push_back({ 1.0, next });
        for (auto& point : map.Map) { point.second -= origin; }
        out.push_back(std::move(map));
    }
    return out;
}

void Game::EditorFixJiroDrift() {
    auto* course = EditorCourse();
    if (course == nullptr || course->Measures.empty()) { return; }
    const bool branched = std::ranges::any_of(course->Measures, [](const tja::Measure& m) {
        return std::ranges::any_of(m.Commands, [](const tja::Command& c) { return tja::StartsWithKey(c.Text, "#BRANCHSTART"); });
    });
    if (branched) { EditorMessage("譜面分岐のあるコースは補正できません"); return; }
    const int count = (int)course->Measures.size();
    int first = 0, last = count - 1;
    if (Editor.Selecting) { const auto [a, b] = EditorSelection(); first = std::clamp(a.Measure, 0, count - 1); last = std::clamp(b.Measure, first, count - 1); }
    // 前に補正で入れた #DELAY (印のコメント付き) は外してから計り直す: 外さないと、その #DELAY も「本来の時刻」に入ってしまい、
    // 補正するたびに同じ分の #DELAY が増える
    static constexpr std::string_view mark = "// 次郎ずれ補正";
    bool changed = false;
    int removedFix = 0;
    for (int m = std::max(first, 1); m <= last + 1 && m < count; ++m) {
        auto& cmds = course->Measures[(size_t)m].Commands;
        const auto isFix = [](const tja::Command& c) { return tja::StartsWithKey(c.Text, "#DELAY") && c.Text.find(mark) != std::string::npos; };
        if (std::ranges::none_of(cmds, isFix)) { continue; }
        if (!changed) { EditorChange(); changed = true; }
        removedFix += (int)std::erase_if(cmds, isFix);
        ++Editor.Revision;
    }
    // 本来の時刻: 次郎と同じ読み方 (命令の決まった文字数・小節の途中の #MEASURE は次の小節から) で、ミリ秒の切り捨てだけを
    // しない時刻。通常の読み方の時刻と比べると、ギミックの譜面では読み方の違いを「ずれ」と取り違えてしまう
    std::vector<std::vector<double>> idealCmd, jiroCmd;
    const auto ideal = EditorJiroMeasureMaps(false, nullptr, &idealCmd);
    const auto jiro = EditorJiroMeasureMaps(true, nullptr, &jiroCmd);
    // 次郎は小節の頭と #BPMCHANGE の位置で時刻をミリ秒の整数に切り捨てて、そこから先を数え直すので、ずれはその位置ごとに増える。
    // 小節の頭 (小節の途中の #BPMCHANGE より前の音符) と、各 #BPMCHANGE の直後 (その後ろの音符) で、次郎の時刻が本来より
    // 1ms 以上ずれていれば、その分 (ミリ秒の整数) の #DELAY を入れる。#DELAY は後ろの時刻をちょうどその分だけずらすので、
    // 入れた分を足しながら順に決める
    //   drift = 本来 - 次郎。正 = 次郎が早い (正の拍の長さの切り捨て) → 正の #DELAY で遅らせる
    //                        負 = 次郎が遅い (負の BPM・負の #DELAY の 0 方向への切り捨て) → 負の #DELAY で早める
    struct Insert { int Measure; size_t After; int64_t Num, Den; double Ms; };    // After: この番号の命令の直後 (SIZE_MAX = 小節の頭)
    std::vector<Insert> inserts;
    int inserted = 0;
    double early = 0, late = 0, worst = 0, added = 0;
    auto check = [&](int m, size_t after, int64_t num, int64_t den, double idealTime, double jiroTime) {
        const double drift = idealTime - (jiroTime + added);
        if (std::abs(drift) < 1.0 - 1e-6) { worst = std::max(worst, std::abs(drift)); return; }
        // 次郎は #DELAY を (int)(秒 × 1000) で 0 方向に切り捨てるので、ミリ秒の整数を 0 方向に丸めて書く
        const double ms = drift > 0 ? std::floor(drift + 1e-6) : -std::floor(-drift + 1e-6);
        inserts.push_back({ m, after, num, den, ms });
        added += ms;
        ++inserted;
        (ms > 0 ? early : late) += std::abs(ms);
        worst = std::max(worst, std::abs(drift - ms));
    };
    for (int m = first; m <= last && m < count; ++m) {
        const auto& cmds = course->Measures[(size_t)m].Commands;
        if (m >= 1) { check(m, SIZE_MAX, 0, 1, ideal[(size_t)m].Map.front().second, jiro[(size_t)m].Map.front().second); }
        for (size_t ci = 0; ci < cmds.size(); ++ci) {
            // 小節の頭の #BPMCHANGE は小節の頭と同じ時刻なので、小節の頭で見た分で足りる
            if (cmds[ci].Num == 0 || !tja::StartsWithKey(cmds[ci].Text, "#BPMCHANGE")) { continue; }
            check(m, ci, cmds[ci].Num, cmds[ci].Den, idealCmd[(size_t)m][ci], jiroCmd[(size_t)m][ci]);
        }
    }
    // 範囲の次の小節の頭 (範囲の最後のずれを打ち消す)
    if (last + 1 < count) { check(last + 1, SIZE_MAX, 0, 1, ideal[(size_t)last + 1].Map.front().second, jiro[(size_t)last + 1].Map.front().second); }
    if (!inserts.empty() && !changed) { EditorChange(); changed = true; }
    // 後ろから入れる (前の命令の番号がずれないように)
    for (auto it = inserts.rbegin(); it != inserts.rend(); ++it) {
        auto& cmds = course->Measures[(size_t)it->Measure].Commands;
        const std::string text = "#DELAY " + EditorNum(it->Ms / 1000.0) + " " + std::string(mark);
        if (it->After == SIZE_MAX) { tja::Document::AddCommand(course->Measures[(size_t)it->Measure], 0, 1, text); }
        else { cmds.insert(cmds.begin() + (ptrdiff_t)it->After + 1, tja::Command{ it->Num, it->Den, text }); }
        ++Editor.Revision;
    }
    if (inserted == 0) {
        if (changed) { ++Editor.Revision; }
        EditorMessage(changed ? "前の補正の #DELAY (" + std::to_string(removedFix) + " か所) を外しました。補正するずれはありません"
                              : "補正するずれはありませんでした (次郎の時刻と本来の時刻の差は 1ms 未満)");
        return;
    }
    ++Editor.Revision;
    std::string detail;
    if (early > 0) { detail += "早くなる分 " + EditorNum(early) + "ms"; }
    if (late > 0) { detail += (detail.empty() ? "" : "・") + std::string("遅くなる分 ") + EditorNum(late) + "ms"; }
    EditorMessage(std::to_string(inserted) + " か所に #DELAY を入れ、次郎の切り捨てでずれる分 (" + detail + ") を打ち消しました"
        + (EditorJiroPreviewEnabled() ? "" : "  ※ 次郎形式再生ボタンで、次郎の時刻で確かめられます"));
}


void Game::EditorInsertFrameStep(const std::string& params) { EditorRebuildRange(0, params); }
void Game::EditorInsertConvulsion(const std::string& params) { EditorRebuildRange(1, params); }

// 選んだ範囲を別の小節に分けて作り直す。範囲の前と後ろの部分は、拍子を短くした小節として残す。叩く時刻は変わらない
//   kind 0 (コマ送り): 音符ごとに「止まる (疑似停止) → 次の音符までの距離 × 倍率だけ瞬間移動 (バグ式)」
//   kind 1 (痙攣): 音符の間隔に合わせた区切りごとに「速く前へ進む → 振れ幅だけ後ろへ戻る」(進む距離と時間の合計は元と同じなので、音符は元の速さで来ながら震える)
void Game::EditorRebuildRange(int kind, const std::string& params) {
    auto* course = EditorCourse();
    if (course == nullptr) { return; }
    const char* what = kind == 0 ? "コマ送り" : "痙攣";
    if (!Editor.Selecting) { EditorMessage(std::string(what) + "にする範囲を選んでください (Shift+クリック / Shift+矢印)"); return; }
    std::vector<std::string> args;
    for (auto part : split(params, ' ')) { if (!tja::Trim(part).empty()) { args.emplace_back(tja::Trim(part)); } }
    auto arg = [&](size_t i, const char* def) { return EditorParseFrac(i < args.size() ? std::string_view(args[i]) : std::string_view(def)); };
    int64_t kn = 1, kd = 1, an = 1, ad = 2;
    if (kind == 0) {
        const auto scale = arg(0, "1");
        if (!scale || !EditorToRational(*scale, kn, kd)) { EditorMessage("移動距離の倍率は正の値にしてください (例: 1)"); return; }
    }
    else {
        // 振れ幅だけを指定する (以前の「間隔 振れ幅」の形で書かれていたら最後の値を振れ幅として使う)
        const auto amplitude = arg(args.empty() ? 0 : args.size() - 1, "1/2");
        if (!amplitude || !EditorToRational(*amplitude, an, ad) || an >= ad) {
            EditorMessage("振れ幅は 0 より大きく 1 より小さくしてください (例: 1/2)"); return;
        }
    }
    const auto [a, b] = EditorSelection();
    const int count = (int)course->Measures.size();
    const int first = std::clamp(a.Measure, 0, count - 1), last = std::clamp(b.Measure, first, count - 1);
    for (int m = first; m <= last; ++m) {
        for (const auto& c : course->Measures[(size_t)m].Commands) {
            const bool timing = tja::StartsWithKey(c.Text, "#BPMCHANGE") || tja::StartsWithKey(c.Text, "#MEASURE") || tja::StartsWithKey(c.Text, "#DELAY");
            if (timing && !(m == first && c.Num == 0)) { EditorMessage("範囲の小節に #BPMCHANGE・#MEASURE・#DELAY があると使えません (範囲の始まりの小節の頭は可)"); return; }
            const std::string key = EditorCommandKey(c.Text);
            if (key == "#BRANCHSTART" || key == "#BRANCHEND" || key == "#N" || key == "#E" || key == "#M") { EditorMessage("範囲に譜面分岐があると使えません"); return; }
        }
    }
    const EditorTiming timing = EditorTimingAt(first);
    int64_t rn = 0, rd = 0;
    if (!(timing.Bpm > 0) || !EditorToRational(timing.Measure, rn, rd)) { EditorMessage("負の BPM・拍子の所では使えません"); return; }
    const double B = timing.Bpm;
    // 位置は「小節 first の頭からの長さ (4/4 の小節を 1 とする分数)」で表す
    struct Q { int64_t N = 0, D = 1; };
    auto norm = [](Q q) { tja::Reduce(q.N, q.D); return q; };
    auto absolute = [&](int m, int64_t num, int64_t den) { return norm({ ((int64_t)(m - first) * den + num) * rn, den * rd }); };
    auto less = [](const Q& x, const Q& y) { return x.N * y.D < y.N * x.D; };
    auto sub = [&](const Q& x, const Q& y) { return norm({ x.N * y.D - y.N * x.D, x.D * y.D }); };
    const Q total = absolute(last + 1, 0, 1);
    const Q start = absolute(a.Measure < first ? first : a.Measure, a.Num, std::max<int64_t>(a.Den, 1));
    // 範囲の終わり = 選んだ最後の位置の 1 グリッド後 (小節の終わりを超えない)
    Q end = absolute(b.Measure, std::min<int64_t>(b.Num + 1, b.Den), std::max<int64_t>(b.Den, 1));
    if (less(total, end)) { end = total; }
    if (!less(start, end)) { EditorMessage("範囲が短すぎます"); return; }
    // 範囲の音符・命令を集める (範囲の前・後ろのものは、分けた前後の小節に残す)
    struct Item { Q At; char Type = 0; std::string Text; };
    std::vector<Item> before, inside, after;
    for (int m = first; m <= last; ++m) {
        const auto& measure = course->Measures[(size_t)m];
        auto place = [&](Item it) {
            if (less(it.At, start)) { before.push_back(std::move(it)); }
            else if (less(it.At, end)) { inside.push_back(std::move(it)); }
            else { after.push_back(std::move(it)); }
        };
        for (const auto& n : measure.Notes) { place({ absolute(m, n.Num, n.Den), n.Type, {} }); }
        for (const auto& c : measure.Commands) {
            if (tja::StartsWithKey(c.Text, "#BPMCHANGE") || tja::StartsWithKey(c.Text, "#MEASURE") || tja::StartsWithKey(c.Text, "#DELAY")) { continue; }
            place({ absolute(m, c.Num, c.Den), 0, c.Text });
        }
    }
    // 範囲の前の小節線の表示 (範囲の後で元に戻す)
    bool barline = true;
    for (int m = 0; m < first; ++m) {
        for (const auto& c : course->Measures[(size_t)m].Commands) {
            if (tja::StartsWithKey(c.Text, "#BARLINEOFF")) { barline = false; }
            else if (tja::StartsWithKey(c.Text, "#BARLINEON")) { barline = true; }
        }
    }
    const std::string bpmText = JiroBpm(B), restoreMeasure = "#MEASURE " + EditorFracText(timing.Measure.Num, timing.Measure.Den);
    // 次郎が読める長さの分数 (書いた値を Written に返す)
    auto jiroQ = [&](const Q& q) { const auto [n, d] = JiroFraction(q.N, q.D); return Q{ n, d }; };
    auto qText = [](const Q& q) { return std::to_string(q.N) + "/" + std::to_string(q.D); };
    auto qValue = [](const Q& q) { return (double)q.N / (double)q.D; };
    auto add = [&](const Q& x, const Q& y) { return norm({ x.N * y.D + y.N * x.D, x.D * y.D }); };
    // 区間 [from, to) の音符・命令を、長さ to - from の小節に入れる
    auto fill = [&](tja::Measure& out, const std::vector<Item>& items, const Q& from, const Q& to) {
        const Q length = sub(to, from);
        for (const auto& it : items) {
            if (less(it.At, from) || !less(it.At, to)) { continue; }
            const Q rel = sub(it.At, from);
            int64_t pn = rel.N * length.D, pd = rel.D * length.N;
            tja::Reduce(pn, pd);
            if (it.Text.empty()) { tja::Document::SetNote(out, pn, pd, it.Type); } else { tja::Document::AddCommand(out, pn, pd, it.Text); }
        }
    };
    std::vector<tja::Measure> built;
    // 作った小節ごとの本来の時間 (ミリ秒) と、流れる距離 (小節)。Adjust の小節は最後に次郎の整数ミリ秒に合わせて BPM と拍子を書き直す
    // FreeMeasure: 拍子 (距離) をずらしてもよい小節 (止まる小節。距離はほぼ 0 なので、拍子を少し変えても見え方は変わらない)
    struct Plan { double Ms = 0; double Distance = 0; bool Adjust = true; bool FreeMeasure = false; bool Note = false; };
    std::vector<Plan> plans;
    auto push = [&](tja::Measure m, const Q& duration, const Q& distance, bool adjust = true, bool freeMeasure = false) {
        const bool note = std::ranges::any_of(m.Notes, [](const tja::Note& n) { return n.Num == 0; });
        plans.push_back({ 240000.0 * qValue(duration) / B, qValue(distance), adjust, freeMeasure, note });
        built.push_back(std::move(m));
    };
    // 範囲の始まりの小節の頭の #DELAY は残す (補正の #DELAY などを消さない)
    std::vector<std::string> headDelays;
    for (const auto& c : course->Measures[(size_t)first].Commands) {
        if (c.Num == 0 && tja::StartsWithKey(c.Text, "#DELAY")) { headDelays.push_back(c.Text); }
    }
    auto addHeadDelays = [&](tja::Measure& m) { for (const auto& t : headDelays) { m.Commands.insert(m.Commands.begin() + 2, { 0, 1, t }); } };
    // 範囲の前の部分: 元の BPM・拍子のまま、長さだけ短い小節
    if (less(Q{ 0, 1 }, start)) {
        tja::Measure head;
        head.Commands.push_back({ 0, 1, "#BPMCHANGE " + bpmText });
        head.Commands.push_back({ 0, 1, "#MEASURE " + qText(jiroQ(start)) });
        fill(head, before, Q{ 0, 1 }, start);
        addHeadDelays(head);
        push(std::move(head), start, start);
    }
    std::string summary;
    if (kind == 1) {
        // 痙攣: 音符の時刻で範囲を切り、その間を「一番細かい音符の間隔 (4 分より粗ければ 4 分)」に近い長さで等分した区切り。
        // 音符は必ず区切りの頭 (前へ進む小節の頭) に来る。区切りの長さ len、戻る距離 a = len × 振れ幅、
        // 前へ進む小節は 距離 len + a を 時間 len - a で進み (BPM = B × (len + a) / (len - a))、戻る小節は BPM -B・長さ -a (時間 a、距離 -a)
        std::vector<Q> cuts{ start };
        for (const auto& it : inside) { if (it.Text.empty() && less(start, it.At)) { cuts.push_back(it.At); } }
        std::ranges::sort(cuts.begin() + 1, cuts.end(), less);
        cuts.erase(std::unique(cuts.begin(), cuts.end(), [](const Q& x, const Q& y) { return x.N == y.N && x.D == y.D; }), cuts.end());
        cuts.push_back(end);
        // 区切りの基準の長さ: 音符と音符の間隔 (範囲の始まり・終わりとの間は含めない) の一番短いもの。音符が 2 つ未満なら 16 分
        Q unit{ 1, 4 };
        bool found = false;
        for (size_t i = 1; i + 2 < cuts.size(); ++i) {
            const Q gap = sub(cuts[i + 1], cuts[i]);
            if (!found || less(gap, unit)) { unit = gap; found = true; }
        }
        if (!found) { unit = { 1, 16 }; }
        if (less(Q{ 1, 4 }, unit)) { unit = { 1, 4 }; }
        std::vector<std::pair<Q, Q>> slices;
        for (size_t i = 0; i + 1 < cuts.size(); ++i) {
            const Q gap = sub(cuts[i + 1], cuts[i]);
            if (gap.N <= 0) { continue; }
            const int64_t pieces = std::max<int64_t>(1, std::llround(qValue(gap) / qValue(unit)));
            if (pieces > 2048) { EditorMessage("区切りが多すぎます (2048 まで)。範囲を短くしてください"); return; }
            const Q piece = norm({ gap.N, gap.D * pieces });
            Q from = cuts[i];
            for (int64_t k = 0; k < pieces; ++k) {
                const Q to = k + 1 == pieces ? cuts[i + 1] : add(from, piece);
                slices.push_back({ from, to });
                from = to;
            }
        }
        if (slices.size() > 2048) { EditorMessage("区切りが多すぎます (2048 まで)。間隔を大きくするか、範囲を短くしてください"); return; }
        // 戻る間に音符があると、その音符は正しく流せないので使えない
        for (const auto& [from, to] : slices) {
            const Q len = sub(to, from), back = norm({ len.N * an, len.D * ad });
            const Q turn = sub(to, back);
            for (const auto& it : inside) {
                if (it.Text.empty() && !less(it.At, turn) && less(it.At, to)) {
                    EditorMessage("音符が戻る所にかかります。振れ幅を小さくしてください"); return;
                }
            }
        }
        bool firstMeasure = true;
        for (const auto& [from, to] : slices) {
            const Q len = sub(to, from), back = norm({ len.N * an, len.D * ad });
            const Q turn = sub(to, back);                        // 前へ進む小節の終わり (時間で len - a)
            const Q forward = jiroQ(add(len, back));             // 前へ進む距離 (書いた値)
            const Q backward = jiroQ(norm({ -back.N, back.D }));  // 戻る距離 (負)
            tja::Measure go;
            // 時間を len - a に保つ BPM = B × 書いた距離 / (len - a)
            go.Commands.push_back({ 0, 1, "#BPMCHANGE " + JiroBpm(B * qValue(forward) / qValue(sub(turn, from))) });
            go.Commands.push_back({ 0, 1, "#MEASURE " + qText(forward) });
            if (firstMeasure) { go.Commands.push_back({ 0, 1, "#BARLINEOFF" }); firstMeasure = false; }
            fill(go, inside, from, turn);
            if (built.empty()) { addHeadDelays(go); }
            push(std::move(go), sub(turn, from), add(len, back));
            tja::Measure ret;
            // 時間を a に保つ BPM = -B × 書いた距離 / a
            ret.Commands.push_back({ 0, 1, "#BPMCHANGE " + JiroBpm(B * qValue(backward) / qValue(back)) });
            ret.Commands.push_back({ 0, 1, "#MEASURE " + qText(backward) });
            fill(ret, inside, turn, to);     // 音符以外の命令 (#SCROLL など) だけが入る
            push(std::move(ret), back, norm({ -back.N, back.D }));
        }
        summary = std::to_string(slices.size()) + " 区切り (1 区切り " + qText(unit) + " 小節前後) の痙攣にしました";
    }
    else {
    // 音符ごとの区切り: 範囲の始まり・音符の時刻 (同じ時刻はまとめる)・範囲の終わり
    std::vector<Q> cuts{ start };
    for (const auto& it : inside) {
        if (it.Text.empty() && it.Type != '8' && less(cuts.back(), it.At)) { cuts.push_back(it.At); }
    }
    std::ranges::sort(cuts.begin() + 1, cuts.end(), less);
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](const Q& x, const Q& y) { return x.N == y.N && x.D == y.D; }), cuts.end());
    cuts.push_back(end);
    if (cuts.size() - 1 > 1024) { EditorMessage("音符が多すぎます (1024 個まで)。範囲を短くしてください"); return; }
    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
        const Q length = sub(cuts[i + 1], cuts[i]);
        if (length.N <= 0) { continue; }
        // 音符は元の BPM のごく短い小節 (1/1000 小節。区間の半分まで) に置く: 1/1000 の BPM の所に置くと、
        // 次郎では音符もその BPM で流れて、判定を過ぎてもレーンに長く残ってしまう
        const bool noteHere = std::ranges::any_of(inside, [&](const Item& it) { return it.Text.empty() && it.Type != '8' && it.At.N == cuts[i].N && it.At.D == cuts[i].D; });
        Q stopFrom = cuts[i];
        if (noteHere) {
            Q eps{ 1, 1000 };
            if (!less(norm({ eps.N * 2, eps.D }), length)) { eps = norm({ length.N, length.D * 2 }); }
            eps = jiroQ(eps);
            stopFrom = add(cuts[i], eps);
            tja::Measure hold;
            hold.Commands.push_back({ 0, 1, "#BPMCHANGE " + bpmText });
            hold.Commands.push_back({ 0, 1, "#MEASURE " + qText(eps) });
            if (i == 0) { hold.Commands.push_back({ 0, 1, "#BARLINEOFF" }); }
            fill(hold, inside, cuts[i], stopFrom);
            if (built.empty()) { addHeadDelays(hold); }
            push(std::move(hold), eps, eps);
        }
        // 止まる: 拍子を 1/1000 にして (流れる距離はほぼ 0)、時間を保つ BPM にする。拍子は次郎が読める長さの分数にし、
        // その値に合わせて BPM = B × 書いた拍子 / 長さ にする (長い分数を書くと次郎では途中で切れて、譜面がとても遅くなる)
        const Q stopLength = sub(cuts[i + 1], stopFrom);
        const Q stopMeasure = jiroQ(norm({ stopLength.N, stopLength.D * 1000 }));
        tja::Measure stop;
        stop.Commands.push_back({ 0, 1, "#BPMCHANGE " + JiroBpm(B * qValue(stopMeasure) / qValue(stopLength)) });
        stop.Commands.push_back({ 0, 1, "#MEASURE " + qText(stopMeasure) });
        if (i == 0 && !noteHere) { stop.Commands.push_back({ 0, 1, "#BARLINEOFF" }); }
        fill(stop, inside, stopFrom, cuts[i + 1]);
        if (built.empty()) { addHeadDelays(stop); }
        push(std::move(stop), stopLength, stopMeasure, true, true);
        // 瞬間移動 (バグ式): BPM X と -X の 0 秒の小節で、次の音符までの距離 × 倍率だけ進める
        Q distance = norm({ length.N * kn, length.D * kd });
        tja::Measure jump;
        jump.Resolution = 2;
        // X と -X は同じ桁で書く (JiroBpm(-B) は符号の分だけ桁が減り、前半と後半の時間が打ち消し合わなくなる)。
        // 前半の時間 h = 120000 × 距離 / X を「整数 + 0.5」にして、次郎の切り捨てでも前半と後半が必ず打ち消し合うようにする
        const Q jumpDistance = jiroQ(distance);
        std::string jumpText = JiroBpm(B, 6);
        {
            const double r = qValue(jumpDistance), h0 = 120000.0 * r / B;
            for (double h : { std::floor(h0) + 0.5, h0 }) {
                if (!(h > 0)) { continue; }
                const std::string t = JiroBpm(120000.0 * r / h, 6);
                const double x = std::strtod(t.c_str(), nullptr);
                if (!(x > 0)) { continue; }
                const double game = JiroTrunc(60000.0 / x * 1.0 / 2 * 4.0 * r) + JiroTrunc(60000.0 / -x * ((1.0 - 0.5) * 4.0 * r));
                const double editor = JiroTrunc(60000.0 / x * 4.0 * r * 0.5) + JiroTrunc(60000.0 / -x * (0.5 * 4.0 * r));
                if (game == 0 && editor == 0) { jumpText = t; break; }
            }
        }
        jump.Commands.push_back({ 0, 1, "#BPMCHANGE " + jumpText });
        jump.Commands.push_back({ 0, 1, "#MEASURE " + qText(jumpDistance) });
        jump.Commands.push_back({ 1, 2, "#BPMCHANGE -" + jumpText });
        push(std::move(jump), Q{ 0, 1 }, distance, false);     // 0 秒 (X と -X の切り捨ては打ち消し合う)
    }
    summary = std::to_string(cuts.size() - 1) + " コマのコマ送りにしました";
    }
    // 範囲の後ろの部分: 元の BPM と小節線で、長さだけ短い小節
    if (less(end, total)) {
        tja::Measure tail;
        tail.Commands.push_back({ 0, 1, "#BPMCHANGE " + bpmText });
        tail.Commands.push_back({ 0, 1, "#MEASURE " + qText(jiroQ(sub(total, end))) });
        // 元の小節の途中なので小節線は出さない (次の小節の頭で元の小節線の表示に戻す)
        tail.Commands.push_back({ 0, 1, "#BARLINEOFF" });
        fill(tail, after, end, total);
        push(std::move(tail), sub(total, end), sub(total, end));
    }
    double worstJiro = 0, worstNormal = 0;
    // 次郎は #BPMCHANGE のたびに小節の時間をミリ秒の整数に切り捨てるので、そのままでは区切りごとに最大 1ms ずつ早くなる。
    // 小節ごとに「本来の時刻を丸めた整数ミリ秒」までの時間 D を決め、拍子 (= 流れる距離) はそのままで、小節の時間が
    // D よりほんの少しだけ長く (D + 0.002ms 程度) なる BPM を書く。次郎 (切り捨て) では D ちょうど、通常の読み方でも
    // ほぼ D になるので、どちらの形式でも本来の時刻からのずれは 0.5ms 程度に収まる
    // (拍子を D + 0.5ms 分に伸ばすと、通常の読み方では区切りごとに 0.5ms ずつ遅れ、距離も変わってしまう)
    {
        double origin = 0;
        const auto ideal = EditorJiroMeasureMaps(false, &origin);
        const auto real = EditorJiroMeasureMaps(true);
        double delayIdeal = 0, delayJiro = 0;
        for (const auto& t : headDelays) {
            const double v = std::atof(tja::Trim(std::string_view(t).substr(6)).data());
            delayIdeal += v * 1000.0; delayJiro += JiroTrunc(v * 1000.0);
        }
        double want = ideal[(size_t)first].Map.front().second + origin + delayIdeal;
        double now = std::round(real[(size_t)first].Map.front().second + origin) + delayJiro;
        auto value = [](const std::string& text, size_t key) { return std::strtod(std::string(tja::Trim(std::string_view(text).substr(key))).c_str(), nullptr); };
        auto writtenMs = [&](const tja::Measure& m) {
            const double bv = value(m.Commands[0].Text, 10);
            const auto f = EditorParseFrac(std::string_view(m.Commands[1].Text).substr(8));
            return bv != 0 && f && f->Den != 0 ? JiroTrunc(60000.0 / bv * (4.0 * f->Value())) : 0.0;
        };
        // 小節の時間が D 以上 D + 0.5 未満 (できるだけ D に近い) になる書き方を探す。返り値はその時間 (見つからなければ負)
        auto fit = [&](tja::Measure& m, double D, bool freeMeasure) {
            const auto f = EditorParseFrac(std::string_view(m.Commands[1].Text).substr(8));
            if (!f || f->Den == 0 || f->Value() == 0) { return -1.0; }
            const double r0 = f->Value();
            std::string bestBpm, bestMeasure;
            double best = -1;
            auto consider = [&](const std::string& bpmText, double r, const std::string& measureText) {
                const double bv = std::strtod(bpmText.c_str(), nullptr);
                if (bv == 0 || !std::isfinite(bv)) { return; }
                const double ms = 60000.0 / bv * (4.0 * r);
                // 掛ける順番による誤差でも D を下回らない余裕を持たせる (ゲームと次郎の計算の順番は違うことがある)
                if (!(ms - D >= 1e-4 && ms - D < 0.5) || JiroTrunc(ms) != D || JiroTrunc(60000.0 / bv * 4.0 * r) != D || JiroTrunc(240000.0 * r / bv) != D) { return; }
                if (best < 0 || ms < best) { best = ms; bestBpm = bpmText; bestMeasure = measureText; }
            };
            for (double extra : { 0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.4 }) {
                // 拍子 (距離) はそのままで BPM を合わせる
                consider(JiroBpm(240000.0 * r0 / (D + extra)), r0, m.Commands[1].Text);
                // 止まる小節は、BPM を先に決めて拍子 (次郎が読める分数) を合わせてもよい (BPM の桁が足りない極端に遅い BPM でも合う)
                if (freeMeasure) {
                    const std::string bpmText = JiroBpm(240000.0 * r0 / (D + extra));
                    const double bv = std::strtod(bpmText.c_str(), nullptr);
                    const auto [n, d] = JiroFraction(std::llround((D + extra) * bv / 240000.0 * 1e12), 1000000000000LL);
                    if (n != 0) { consider(bpmText, (double)n / (double)d, "#MEASURE " + std::to_string(n) + "/" + std::to_string(d)); }
                }
                if (best >= 0 && best - D <= extra + 1e-9) { break; }
            }
            if (best < 0) { return -1.0; }
            m.Commands[0].Text = "#BPMCHANGE " + bestBpm;
            m.Commands[1].Text = bestMeasure;
            return best;
        };
        auto exactMs = [&](const tja::Measure& m) {
            const double bv = value(m.Commands[0].Text, 10);
            const auto f = EditorParseFrac(std::string_view(m.Commands[1].Text).substr(8));
            return bv != 0 && f && f->Den != 0 ? 240000.0 * f->Value() / bv : 0.0;
        };
        // normal = 通常の読み方 (切り捨て無し) の時刻。少しずつ長めに書く分は、次郎の目標を半分だけ早めて両方に分ける。
        // 範囲より前で次郎がもう早くなっている分 (offset) はそのまま保つ: ここで取り戻すと、通常の読み方では範囲から後ろが
        // その分だけ遅れてしまう (次郎のずれは「次郎ずれ補正」で直す)
        const double offset = want - now;
        double normal = want;
        for (size_t k = 0; k < built.size(); ++k) {
            if (plans[k].Note) {
                worstJiro = std::max(worstJiro, std::abs(now + offset - want));
                worstNormal = std::max(worstNormal, std::abs(normal - want));
            }
            want += plans[k].Ms;
            if (!plans[k].Adjust) { continue; }        // 0 秒の小節 (前半と後半が打ち消し合う)
            if (plans[k].Distance != 0) {
                // 1ms 未満の小節も 1ms にする: 次郎で 0ms・通常で 0.7ms のような小節があると、その差は後ろの小節で取り戻せず
                // (どの小節も通常の方が少し長い)、音符ごとに積み重なってしまう
                const double target = std::max(now + 1, std::round(want - offset - std::max(0.0, normal - now - offset) / 2)), D = target - now;
                if (D < 1e9) {
                    if (const double ms = fit(built[k], D, plans[k].FreeMeasure); ms >= 0) { now = target; normal += ms; continue; }
                }
            }
            now += writtenMs(built[k]);
            normal += exactMs(built[k]);
        }
    }
    EditorChange();
    const int removed = last - first + 1;
    course->Measures.erase(course->Measures.begin() + first, course->Measures.begin() + last + 1);
    course->Measures.insert(course->Measures.begin() + first, built.begin(), built.end());
    // その後ろで元の BPM・拍子・小節線に戻す (同じ種類の命令がもうあれば足さない)
    const size_t next = (size_t)first + built.size();
    if (next >= course->Measures.size()) { course->Measures.emplace_back(); }
    auto& restore = course->Measures[next].Commands;
    std::vector<tja::Command> head;
    for (const std::string& t : { "#BPMCHANGE " + bpmText, restoreMeasure, std::string(barline ? "#BARLINEON" : "#BARLINEOFF") }) {
        const std::string key = EditorCommandKey(t);
        if (std::ranges::none_of(restore, [&](const tja::Command& c) { return c.Num == 0 && EditorCommandKey(c.Text) == key; })) { head.push_back({ 0, 1, t }); }
    }
    restore.insert(restore.begin(), head.begin(), head.end());
    EditorRemapFolds(first, removed, (int)built.size());
    const bool hasscroll = std::ranges::any_of(course->Header, [](const std::string& h) { return tja::StartsWithKey(h, "#HBSCROLL") || tja::StartsWithKey(h, "#BMSCROLL"); });
    if (!hasscroll) { course->Header.push_back("#HBSCROLL"); }
    Editor.Selecting = false;
    Editor.CursorMeasure = first;
    Editor.CursorSlot = 0;
    EditorClamp();
    summary += " (作り直した所の音符の時刻のずれ: 次郎形式 最大 " + std::format("{:.1f}", worstJiro) + "ms・通常 最大 " + std::format("{:.1f}", worstNormal) + "ms)";
    EditorMessage("範囲を分けて、" + summary + (hasscroll ? "" : "  (#HBSCROLL を追加)")
        + (EditorJiroPreviewEnabled() ? "" : "  ※ 次郎形式再生ボタンで次郎の時刻で確かめられます"));
}
