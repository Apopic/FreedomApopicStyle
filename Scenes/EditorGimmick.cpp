// 譜面制作: ギミックの一覧・組み立て・挿入
#include "../Game.hpp"
#include "../Library/JiroNumber.hpp"

auto Game::EditorParseFrac(std::string_view text) -> std::optional<EditorFrac> {
    text = tja::Trim(text);
    if (text.empty()) { return std::nullopt; }
    auto num = [](std::string_view v) -> std::optional<double> {
        v = tja::Trim(v);
        if (v.empty()) { return std::nullopt; }
        char* end = nullptr;
        const std::string str(v);
        const double d = std::strtod(str.c_str(), &end);
        if (end != str.c_str() + str.size() || !std::isfinite(d)) { return std::nullopt; }
        return d;
    };
    if (const size_t slash = text.find('/'); slash != std::string_view::npos) {
        const auto n = num(text.substr(0, slash)), d = num(text.substr(slash + 1));
        if (!n || !d || *d == 0) { return std::nullopt; }
        return EditorFrac{ *n, *d };
    }
    const auto n = num(text);
    if (!n) { return std::nullopt; }
    return EditorFrac{ *n, 1 };
}

std::string Game::EditorNum(double v) {
    if (std::abs(v) < 1e-12) { v = 0; }
    std::string out = std::format("{:.6f}", v);
    while (out.find('.') != std::string::npos && (out.back() == '0' || out.back() == '.')) {
        const bool dot = out.back() == '.';
        out.pop_back();
        if (dot) { break; }
    }
    return out == "-0" ? "0" : out;
}

// 分数の文字 (#MEASURE など): 小数を使わない整数の分数にする (次郎が読める 9 文字に収める)。次郎・他のシミュレーターで同じ値に読まれる
std::string Game::EditorFracText(double num, double den) {
    if (den == 0 || !std::isfinite(num / den)) { return EditorNum(num) + "/" + EditorNum(den); }
    const auto [n, d] = JiroRational(num / den);
    return std::to_string(n) + "/" + std::to_string(d);
}

auto Game::EditorTimingAt(int measure) -> EditorTiming {
    const auto* course = EditorCourse();
    if (course == nullptr || measure < 0) { return {}; }
    if (EditorTimingRevision != Editor.Revision || EditorTimingCourse != Editor.Course || EditorTimingCache.size() != course->Measures.size()) {
        EditorTiming t;
        if (const auto v = tja::Document::GetValue(Editor.Doc.Header, "BPM"); !v.empty()) { t.Bpm = std::atof(v.c_str()); }
        auto apply = [&](const tja::Command& c) {
            if (tja::StartsWithKey(c.Text, "#BPMCHANGE")) { t.Bpm = EditorCommandValue(c.Text, 10); }
            else if (tja::StartsWithKey(c.Text, "#MEASURE")) {
                if (auto f = EditorParseFrac(std::string_view(c.Text).substr(8))) { t.Measure = *f; }
            }
            if (t.Bpm == 0 || !std::isfinite(t.Bpm)) { t.Bpm = 120; }
        };
        EditorTimingCache.clear();
        for (const auto& m : course->Measures) {
            for (const auto& c : m.Commands) { if (c.Num == 0) { apply(c); } }
            EditorTimingCache.push_back(t);
            for (const auto& c : m.Commands) { if (c.Num != 0) { apply(c); } }
        }
        EditorTimingAfterLast = t;
        EditorTimingRevision = Editor.Revision;
        EditorTimingCourse = Editor.Course;
    }
    return measure >= (int)EditorTimingCache.size() ? EditorTimingAfterLast : EditorTimingCache[measure];
}

auto Game::EditorGimmicks() -> const std::vector<EditorGimmick>& {
    static const std::vector<EditorGimmick> list = {
        { "BPM変化 (加速・減速)", "倍率 長さ(小節)", "2 1/1", "BPM と #MEASURE に同じ倍率を掛け、その長さだけ速く (遅く) 流す" },
        { "逆走", "長さ(小節) 速さの倍率", "1/2 1", "負の BPM と負の #MEASURE で、音符を逆向きに流す" },
        { "DELAY停止", "止める長さ(小節)", "1/1", "カーソルの位置に #DELAY を入れて譜面を止める (秒数は BPM から計算)" },
        { "疑似停止", "止める長さ(小節)", "1/1", "BPM を 1/1000 にして、その長さだけ止まって見せる (音符は置けない)" },
        { "瞬間移動 (バグ式)", "移動する距離(小節)", "2", "BPM X → -X の 0 秒の小節で、後ろの音符を一瞬で手前へ移す。残像なし" },
        { "瞬間移動 (120000式)", "移動する距離(小節)", "1", "BPM 120000 の小節で移動し、ずれを #DELAY で打ち消す" },
        { "瞬間移動 (BPM計算型)", "長さ(小節) 倍率", "1/4 100", "BPM と #MEASURE に同じ倍率を掛けて、残像つきで素早く動かす" },
        { "途中出現", "出現する位置(小節)", "1/2", "小節の途中から後ろの音符を出現させる (BPM の変化と組み合わせない)" },
        { "痙攣", "長さ(小節) 間隔(分)", "1/4 16", "逆走と順走を細かく繰り返して、音符をその場で震わせる" },
        { "点滅 (逆走式)", "長さ(小節) 間隔(分)", "1/4 16", "瞬間移動で音符を画面の外と行き来させて点滅させる" },
        { "点滅 (120000式)", "長さ(小節) 間隔(分)", "1/4 16", "BPM ±120000 の小節で点滅させる (#DELAY でずれを打ち消す)" },
        { "DELAY±", "長さ(小節)", "1/1", "#DELAY +t と -t を続けて書き、止まったまま離れた音符を判定させる" },
        { "背面停止", "長さ(小節)", "1/1", "疑似停止中に SCROLL 1000 の音符を流し、奥の音符を止めたまま手前を流す" },
        { "背面逆走", "長さ(小節)", "1/1", "逆走中に SCROLL -1 の音符を流す" },
        { "連打背景", "なし (Enter)", "", "1 つ前の小節に黄色連打を重ねる (マイナス #MEASURE 式)" },
        { "ダミーノーツ (逆走式)", "なし (Enter)", "", "カーソルの小節の音符を、譜面の最後に書いたダミーとして同じ場所に重ねて見せる (2 回目からは譜面の最後のずらしを使い回し、ずらしは増やさない)" },
        { "慣性移動", "BPM 時間(小節) 距離(小節) 段数 段ごとの速さの倍率", "200 2/4 4/2 4 1/2", "「BPM の 時間(小節) の長さ」の間に、距離(小節) だけ段数の段に分けて減速しながら進む (例: BPM 200 の 2/4 小節の時間で 4/2 小節ぶん進む)。最後に元の BPM・拍子へ戻す" },
        { "慣性移動 (加速)", "BPM 時間(小節) 距離(小節) 段数 段ごとの速さの倍率", "200 2/4 4/2 4 2", "「BPM の 時間(小節) の長さ」の間に、距離(小節) だけ段数の段に分けて加速しながら進む (例: BPM 200 の 2/4 小節の時間で 4/2 小節ぶん進む)。最後に元の BPM・拍子へ戻す" },
        { "コマ送り (範囲)", "移動距離の倍率", "1", "選んだ範囲を別の小節に分け、音符ごとに「止まる → 次の音符までの距離だけ瞬間移動 (バグ式)」に作り直して、音符が 1 つずつコマ送りで進んで見えるようにする (叩く時刻は変わらない。倍率 1 で元の間隔)" },
        { "痙攣 (範囲)", "振れ幅", "1/2", "選んだ範囲を別の小節に分け、音符の間隔に合わせた区切りごとに「速く前へ進む → 振れ幅 (区切りに対する割合。0 より大きく 1 より小さい) だけ戻る」に作り直して、音符が元の速さで来ながら震えて見えるようにする (区切りは範囲の一番細かい音符の間隔 (4 分より粗い時は 4 分) に自動で合わせる。叩く時刻は変わらない)" },
    };
    return list;
}

std::optional<std::vector<std::string>> Game::EditorBuildGimmick(int index, const std::string& params, int& place, std::string& error) {
    std::vector<std::string> args;
    for (auto part : split(params, ' ')) {
        if (!tja::Trim(part).empty()) { args.emplace_back(tja::Trim(part)); }
    }
    auto frac = [&](size_t i, const char* def) -> std::optional<EditorFrac> {
        return EditorParseFrac(i < args.size() ? std::string_view(args[i]) : std::string_view(def));
    };
    const EditorTiming t = EditorTimingAt(Editor.CursorMeasure);
    const double B = t.Bpm;
    // BPM は次郎が読める 7 文字に収める。X と -X を組で使う所は、符号の分の桁を空けて同じ桁にする (前半と後半が打ち消し合うように)
    const std::string bpm = JiroBpm(B), nbpm = JiroBpm(-B), pairBpm = JiroBpm(std::abs(B), 6);
    const std::string restoreMeasure = "#MEASURE " + EditorFracText(t.Measure.Num, t.Measure.Den);
    std::vector<std::string> out;
    auto restore = [&] { out.push_back("#BPMCHANGE " + bpm); out.push_back(restoreMeasure); };
    auto bad = [&](const char* msg) { error = msg; return std::nullopt; };
    place = 0;
    switch (index) {
    case 0: {   // BPM変化
        const auto x = frac(0, "2"), len = frac(1, "1/1");
        if (!x || !len || x->Value() <= 0 || len->Value() <= 0) { return bad("倍率と長さは正の値にしてください (例: 2 1/1)"); }
        const double k = x->Value();
        if (B * k >= 120000) { return bad("BPM が 120000 以上になります (次郎では落ちます)"); }
        out = { "#BPMCHANGE " + JiroBpm(B * k), "#MEASURE " + EditorFracText(len->Num * k, len->Den), "0," };
        restore();
        break;
    }
    case 1: {   // 逆走
        const auto len = frac(0, "1/2"), x = frac(1, "1");
        if (!len || !x || len->Value() <= 0 || x->Value() <= 0) { return bad("長さと倍率は正の値にしてください (例: 1/2 1)"); }
        out = { "#BPMCHANGE " + JiroBpm(-B * x->Value()), "#MEASURE " + EditorFracText(-len->Num * x->Value(), len->Den), "0," };
        restore();
        break;
    }
    case 2: {   // DELAY停止
        const auto len = frac(0, "1/1");
        if (!len || len->Value() <= 0) { return bad("長さは正の値にしてください"); }
        place = 1;
        out = { "#DELAY " + EditorNum(std::round(len->Value() * 240.0 / std::abs(B) * 1000.0) / 1000.0) };     // 次郎は小数第 3 位まで読む
        break;
    }
    case 3: {   // 疑似停止
        const auto len = frac(0, "1/1");
        if (!len || len->Value() <= 0) { return bad("長さは正の値にしてください"); }
        out = { "#BPMCHANGE " + JiroBpm(B / 1000.0), "#MEASURE " + EditorFracText(len->Num, len->Den * 1000.0), "0," };
        restore();
        break;
    }
    case 4: {   // 瞬間移動 (バグ式)
        const auto d = frac(0, "2");
        if (!d || d->Value() <= 0) { return bad("距離は正の値にしてください"); }
        out = { std::string("#BPMCHANGE ") + (B < 0 ? "-" : "") + pairBpm, "#MEASURE " + EditorFracText(d->Num, d->Den), "0", std::string("#BPMCHANGE ") + (B < 0 ? "" : "-") + pairBpm, "0," };
        restore();
        break;
    }
    case 5: {   // 瞬間移動 (120000式)
        const auto d = frac(0, "1");
        if (!d || d->Value() <= 0) { return bad("距離は正の値にしてください"); }
        out = { "#DELAY " + EditorNum(-std::round(0.002 * d->Value() * 1000.0) / 1000.0), "#BPMCHANGE 120000", "#MEASURE " + EditorFracText(d->Num, d->Den), "0," };
        restore();
        break;
    }
    case 6: {   // 瞬間移動 (BPM計算型)
        const auto len = frac(0, "1/4"), n = frac(1, "100");
        if (!len || !n || len->Value() <= 0 || n->Value() <= 0) { return bad("長さと倍率は正の値にしてください (例: 1/4 100)"); }
        if (B * n->Value() >= 120000) { return bad("BPM × 倍率 が 120000 以上になります (倍率を下げてください)"); }
        out = { "#BPMCHANGE " + JiroBpm(B * n->Value()), "#MEASURE " + EditorFracText(len->Num * n->Value(), len->Den), "#BARLINEOFF", "0," };
        restore();
        out.push_back("#BARLINEON");
        break;
    }
    case 7: {   // 途中出現
        const auto pos = frac(0, "1/2");
        if (!pos || pos->Value() <= 0 || pos->Value() >= t.Measure.Value()) { return bad("出現する位置は 0 より大きく、小節の長さより小さくしてください"); }
        const double rest = t.Measure.Value() - pos->Value();
        out = { "#BPMCHANGE " + bpm, "#MEASURE " + EditorFracText(pos->Num, pos->Den), "0,", "#MEASURE 2/1", "0", std::string("#BPMCHANGE ") + (B < 0 ? "" : "-") + pairBpm, "0,",
            "#BPMCHANGE " + bpm, "#MEASURE " + EditorFracText(t.Measure.Num * pos->Den - pos->Num * t.Measure.Den, t.Measure.Den * pos->Den), "0," };
        restore();
        break;
    }
    case 8: case 9: case 10: {   // 痙攣・点滅
        const auto len = frac(0, "1/4"), iv = frac(1, "16");
        if (!len || !iv || len->Value() <= 0 || iv->Value() < 1) { return bad("長さと間隔を正しく入れてください (例: 1/4 16)"); }
        const double sets = len->Value() * iv->Value();
        const int count = (int)std::llround(sets);
        if (count < 1 || std::abs(sets - count) > 1e-6) { return bad("長さ × 間隔 が整数になるようにしてください (例: 1/4 と 16 → 4 セット)"); }
        if (count > 256) { return bad("長すぎます (256 セットまで)"); }
        const std::string step = EditorFracText(1, iv->Value() * 2);
        for (int i = 0; i < count; ++i) {
            if (index == 8) {
                out.insert(out.end(), { "#BPMCHANGE " + nbpm, "#MEASURE -" + step, "0,", "#BPMCHANGE " + bpm, "#MEASURE " + step, "0," });
            }
            else if (index == 9) {
                out.insert(out.end(), { "#BPMCHANGE " + nbpm, "#MEASURE -2/1", "0", "#BPMCHANGE " + bpm, "0,", "#BPMCHANGE " + bpm, "#MEASURE " + step, "0,",
                    "#BPMCHANGE " + bpm, "#MEASURE 2/1", "0", "#BPMCHANGE " + nbpm, "0,", "#BPMCHANGE " + bpm, "#MEASURE " + step, "0," });
            }
            else {
                out.insert(out.end(), { "#BPMCHANGE -120000", "#MEASURE -2/1", "0,", "#BPMCHANGE " + bpm, "#MEASURE " + step, "0", "#DELAY -0.004", "0,",
                    "#BPMCHANGE 120000", "#MEASURE 2/1", "0,", "#BPMCHANGE " + bpm, "#MEASURE " + step, "0", "#DELAY -0.004", "0," });
            }
        }
        restore();
        break;
    }
    case 11: {  // DELAY±
        const auto len = frac(0, "1/1");
        if (!len || len->Value() <= 0) { return bad("長さは正の値にしてください"); }
        const std::string sec = EditorNum(std::round(len->Value() * 240.0 / std::abs(B) * 1000.0) / 1000.0);
        place = 1;
        out = { "#DELAY " + sec, "#DELAY -" + sec };
        break;
    }
    case 12: {  // 背面停止
        const auto len = frac(0, "1/1");
        if (!len || len->Value() <= 0) { return bad("長さは正の値にしてください"); }
        out = { "#BPMCHANGE " + JiroBpm(B / 1000.0), "#MEASURE " + EditorFracText(len->Num, len->Den * 1000.0), "#SCROLL 1000", "0," };
        restore();
        out.push_back("#SCROLL 1");
        break;
    }
    case 13: {  // 背面逆走
        const auto len = frac(0, "1/1");
        if (!len || len->Value() <= 0) { return bad("長さは正の値にしてください"); }
        out = { "#BPMCHANGE " + nbpm, "#MEASURE " + EditorFracText(-len->Num, len->Den), "#SCROLL -1", "0," };
        restore();
        out.push_back("#SCROLL 1");
        break;
    }
    case 14: {  // 連打背景
        if (Editor.CursorMeasure == 0) { return bad("1 小節目の前には置けません (重ねる小節がありません)"); }
        const EditorTiming prev = EditorTimingAt(Editor.CursorMeasure - 1);
        out = { "#BPMCHANGE " + JiroBpm(prev.Bpm), "#MEASURE " + EditorFracText(-prev.Measure.Num, prev.Measure.Den), "0,",
            "#MEASURE " + EditorFracText(prev.Measure.Num, prev.Measure.Den), "5000000000000000000000000000008," };
        restore();
        break;
    }
    case 15: {  // ダミーノーツ (逆走式)
        const auto* course = EditorCourse();
        // カーソルの小節の頭から譜面の終わりまでの距離 (小節単位。#HBSCROLL では BPM によらず拍子の合計)
        double distance = 0;
        EditorFrac measure = t.Measure;
        for (int m = Editor.CursorMeasure; m < (int)course->Measures.size(); ++m) {
            for (const auto& c : course->Measures[m].Commands) {
                if (c.Num == 0 && tja::StartsWithKey(c.Text, "#MEASURE")) {
                    if (auto f = EditorParseFrac(std::string_view(c.Text).substr(8))) { measure = *f; }
                }
            }
            distance += measure.Value();
            for (const auto& c : course->Measures[m].Commands) {
                if (c.Num != 0 && tja::StartsWithKey(c.Text, "#MEASURE")) {
                    if (auto f = EditorParseFrac(std::string_view(c.Text).substr(8))) { measure = *f; }
                }
            }
        }
        const EditorTiming end = EditorTimingAt((int)course->Measures.size());
        const auto& src = course->Measures[Editor.CursorMeasure];
        std::string notes(std::max<int64_t>(src.Resolution, 1), '0');
        for (const auto& n : src.Notes) {
            const int64_t i = n.Num * (int64_t)notes.size() / std::max<int64_t>(n.Den, 1);
            if (i >= 0 && i < (int64_t)notes.size() && n.Num * (int64_t)notes.size() % std::max<int64_t>(n.Den, 1) == 0) { notes[(size_t)i] = n.Type; }
        }
        if (notes.find_first_not_of('0') == std::string::npos) { return bad("カーソルの小節に音符がありません (ダミーにしたい音符を置いた小節を選んでください)"); }
        place = 2;
        out = { std::string(EditorDummyShiftMark), "#BPMCHANGE " + JiroBpm(-end.Bpm), "#MEASURE " + EditorFracText(-distance, 1), "0,",
            "#BPMCHANGE " + bpm, "#MEASURE " + EditorFracText(t.Measure.Num, t.Measure.Den), notes + "," };
        break;
    }
    case 16:    // 慣性移動 (減速): 倍率 < 1
    case 17: {  // 慣性移動 (加速): 倍率 > 1。どちらも 1 段の長さ (時間) は同じで、流れる速さだけが倍率ずつ変わる
        // 「BPM の 時間(小節) の長さ」を段数で等分し、段 k は 距離 × 倍率^k / Σ倍率^i 小節ぶん進む。
        // #HBSCROLL では、長さ L 小節・BPM b の小節は L 小節ぶん進み、240000 × L / b ミリ秒かかるので、
        // 段の時間をそろえるには BPM_k = BPM × 段数 × L_k / 時間 にする (速さが倍率ずつ変わる)
        const bool accelerate = index == 17;
        const auto base = frac(0, "200"), time = frac(1, "2/4"), distance = frac(2, "4/2"), steps = frac(3, "4"), ratio = frac(4, accelerate ? "2" : "1/2");
        if (!base || !time || !distance || !steps || !ratio || base->Value() <= 0 || time->Value() <= 0 || distance->Value() <= 0
            || steps->Value() < 1 || steps->Value() > 16 || std::floor(steps->Value()) != steps->Value() || ratio->Value() <= 0
            || (accelerate ? ratio->Value() <= 1 : ratio->Value() >= 1)) {
            return bad(accelerate ? "BPM・時間・距離を正の値、段数を 1～16、倍率を 1 より大きくしてください (例: 200 2/4 4/2 4 2)"
                : "BPM・時間・距離を正の値、段数を 1～16、倍率を 0 より大きく 1 より小さくしてください (例: 200 2/4 4/2 4 1/2)");
        }
        const int n = (int)steps->Value();
        const double r = ratio->Value();
        double sum = 0;
        for (int k = 0; k < n; ++k) { sum += std::pow(r, k); }
        for (int k = 0; k < n; ++k) {
            const double length = distance->Value() * std::pow(r, k) / sum;          // 進む距離 = 小節の長さ
            const double speed = base->Value() * n * length / time->Value();         // 段の時間をそろえる BPM
            if (!std::isfinite(speed) || speed < 0.001 || speed >= 120000 || !std::isfinite(length) || length < 0.000001) {
                return bad("BPM が範囲外 (120000 以上か小さすぎる) になります。時間・距離・段数・倍率を調整してください");
            }
            // 拍子は分数で正確に書く: L_k = 距離 × rn^k × rd^(n-1-k) / Σ rn^i × rd^(n-1-i) (大きくなりすぎる時は 1000000 分の 1 の細かさ)
            int64_t num = (int64_t)std::llround(length * 1000000.0), den = 1000000;
            int64_t rn = 0, rd = 0, dn = 0, dd = 0;
            if (EditorToRational(*ratio, rn, rd) && EditorToRational(*distance, dn, dd)) {
                double total = 0, term = 0;
                for (int i = 0; i < n; ++i) {
                    const double t = std::pow((double)rn, i) * std::pow((double)rd, n - 1 - i);
                    total += t;
                    if (i == k) { term = t; }
                }
                if (total * (double)dd < 9e15 && term * (double)dn < 9e15) {
                    num = dn * (int64_t)std::llround(term); den = dd * (int64_t)std::llround(total);
                }
            }
            tja::Reduce(num, den);
            // 次郎が読めない長さの分数は近い分数にし、段の時間が変わらないよう BPM をその値から決め直す
            double written = (double)num / (double)den, stepBpm = speed;
            if ((std::to_string(num) + "/" + std::to_string(den)).size() > 9) {
                std::tie(num, den) = JiroRational(written);
                stepBpm = speed * ((double)num / (double)den) / written;
            }
            out.insert(out.end(), { "#BPMCHANGE " + JiroBpm(stepBpm), "#MEASURE " + std::to_string(num) + "/" + std::to_string(den), "," });
        }
        restore();
        break;
    }
    default:
        return bad("不明なギミックです");
    }
    return out;
}

void Game::EditorInsertGimmick(int index, const std::string& params) {
    auto* course = EditorCourse();
    if (course == nullptr) { return; }
    if (index == 18) { EditorInsertFrameStep(params); return; }     // 範囲を作り直すので別の処理
    if (index == 19) { EditorInsertConvulsion(params); return; }
    int place = 0;
    std::string error;
    const auto lines = EditorBuildGimmick(index, params, place, error);
    if (!lines) { EditorMessage("ギミックを挿入できません: " + error); return; }
    EditorChange();
    const std::string name = EditorGimmicks()[index].Name;
    if (place == 1) {
        auto& m = course->Measures[Editor.CursorMeasure];
        for (const auto& line : *lines) { tja::Document::AddCommand(m, Editor.CursorSlot, EditorDivOf(Editor.CursorMeasure), line); }
    }
    else {
        std::vector<std::string_view> views{ "#START" };
        for (const auto& line : *lines) { views.emplace_back(line); }
        views.emplace_back("#END");
        tja::Document block = tja::Document::Parse(views);
        if (block.Courses.empty()) { EditorMessage("ギミックを挿入できません"); return; }
        auto& added = block.Courses.front();
        // ダミーノーツ: 譜面の最後にもう「ずらし」の小節があれば、新しいずらしは足さず、その後ろの並びに入れる
        if (index == 15 && added.Measures.size() == 2) {
            if (const auto result = EditorPlaceDummy(added.Measures[1]); result != 0) {
                if (result < 0) { return; }     // 入れられない (理由は表示済み)
                ++Editor.Revision;
                EditorClamp();
                EditorMessage("ギミックを挿入しました: " + name + " (譜面の最後のずらしを使い回しました)");
                return;
            }
        }
        if (place == 2) {
            // 最後の小節の後ろ (#END の前の命令より前) に足す
            for (auto& m : added.Measures) { course->Measures.push_back(std::move(m)); }
            for (auto& t : added.Trailing) {
                const std::string key = EditorCommandKey(t);
                if (std::ranges::none_of(course->Trailing, [&](const std::string& c) { return EditorCommandKey(c) == key; })) { course->Trailing.insert(course->Trailing.begin(), std::move(t)); }
            }
        }
        else {
            const int at = Editor.CursorMeasure;
            // 元に戻す命令 (最後の ',' の後ろ) は、元のカーソルの小節の頭に入れる
            // 終点 (カーソルの小節の頭) に同じ種類の命令がもうある時は、その命令が効くので足さない
            auto& target = course->Measures[at];
            std::vector<tja::Command> head;
            for (auto& t : added.Trailing) {
                const std::string key = EditorCommandKey(t);
                const bool exists = std::ranges::any_of(target.Commands, [&](const tja::Command& c) { return c.Num == 0 && EditorCommandKey(c.Text) == key; });
                if (!exists) { head.push_back({ 0, 1, std::move(t) }); }
            }
            target.Commands.insert(target.Commands.begin(), head.begin(), head.end());
            course->Measures.insert(course->Measures.begin() + at, added.Measures.begin(), added.Measures.end());
            EditorRemapFolds(at, 0, (int)added.Measures.size());
        }
    }
    // 次郎のギミックは #BMSCROLL / #HBSCROLL が無いと動かない
    const bool hasscroll = std::ranges::any_of(course->Header, [](const std::string& h) { return tja::StartsWithKey(h, "#HBSCROLL") || tja::StartsWithKey(h, "#BMSCROLL"); });
    if (!hasscroll && index != 2) { course->Header.push_back("#HBSCROLL"); }
    EditorClamp();
    EditorMessage("ギミックを挿入しました: " + name + (!hasscroll && index != 2 ? "  (#HBSCROLL を追加)" : "") + (EditorJiroPreviewEnabled() ? "" : "  ※ 次郎形式再生ボタンで次郎形式の時刻表示に切り替えられます"));
}

// ダミーノーツを、譜面の最後にあるずらしの小節 (印のコメント付き、または「負の BPM・負の拍子・音符なし」で譜面の小節の頭に
// ちょうど戻るもの) の後ろの並びに入れる。並びは「ずらしで戻った位置から先の譜面の小節」と 1 対 1 に対応させる。
// 返り値: 1 = 入れた / 0 = ずらしが無い (新しく足す) / -1 = 入れられない
int Game::EditorPlaceDummy(tja::Measure dummy) {
    auto* course = EditorCourse();
    if (course == nullptr) { return 0; }
    const int count = (int)course->Measures.size();
    auto len = [&](int m) { return EditorTimingAt(m).Measure.Value(); };
    auto dist = [&](int from, int to) { double d = 0; for (int m = from; m < to; ++m) { d += len(m); } return d; };
    auto noNotes = [&](int m) { return course->Measures[(size_t)m].Notes.empty(); };
    // ずらしの小節を後ろから探す
    int shift = -1;
    for (int m = count - 1; m >= 0 && shift < 0; --m) {
        if (std::ranges::any_of(course->Measures[(size_t)m].Commands, [](const tja::Command& c) { return c.Text.find(EditorDummyShiftMark) != std::string::npos; })) { shift = m; }
    }
    if (shift < 0) {
        // 印の無い (前の版で入れた) ずらし: 負の BPM・負の拍子・音符なしで、後ろの小節がすべて正の拍子、かつ戻る距離が譜面の小節の頭にちょうど合う
        for (int m = count - 1; m >= 1; --m) {
            const auto t = EditorTimingAt(m);
            if (t.Bpm < 0 && len(m) < 0 && noNotes(m)) {
                bool tailOk = true;
                for (int k = m + 1; k < count; ++k) { tailOk = tailOk && len(k) > 0 && EditorTimingAt(k).Bpm > 0; }
                double d = 0;
                bool hit = false;
                for (int a = m - 1; a >= 0 && tailOk; --a) { d += len(a); if (std::abs(d + len(m)) < 1e-9) { hit = true; break; } }
                if (tailOk && hit) { shift = m; }
                break;
            }
            if (len(m) < 0 || EditorTimingAt(m).Bpm < 0) { break; }
        }
    }
    if (shift < 0) { return 0; }
    const int b = Editor.CursorMeasure;
    if (b >= shift) { EditorMessage("ダミーノーツの所 (譜面の最後のずらしより後ろ) では使えません"); return -1; }
    const double eps = 1e-9;
    const double back = -len(shift);                       // ずらしで戻る距離
    const double offset = back - dist(b, shift);           // 並びの頭から見たカーソルの小節の位置
    const double length = len(b);
    // 並びの小節 (始まり, 長さ)
    std::vector<std::pair<double, double>> area;
    double total = 0;
    for (int m = shift + 1; m < count; ++m) { area.push_back({ total, len(m) }); total += len(m); }
    const double bpm = EditorTimingAt(b).Bpm;
    auto filler = [&](double l) {
        tja::Measure f;
        f.Commands.push_back({ 0, 1, "#BPMCHANGE " + JiroBpm(bpm) });
        f.Commands.push_back({ 0, 1, "#MEASURE " + EditorFracText(l, 1) });
        return f;
    };
    // 並びの後ろに続ける (間は音符の無い小節で埋める)
    if (offset >= total - eps) {
        if (offset - total > eps) { course->Measures.push_back(filler(offset - total)); }
        course->Measures.push_back(std::move(dummy));
        return 1;
    }
    // 並びの前に入れる (ずらしを伸ばす)
    if (offset + length <= eps) {
        std::erase_if(course->Measures[(size_t)shift].Commands, [](const tja::Command& c) { return c.Num == 0 && tja::StartsWithKey(c.Text, "#MEASURE"); });
        course->Measures[(size_t)shift].Commands.push_back({ 0, 1, "#MEASURE " + EditorFracText(-dist(b, shift), 1) });
        std::vector<tja::Measure> head{ std::move(dummy) };
        if (-offset - length > eps) { head.push_back(filler(-offset - length)); }
        course->Measures.insert(course->Measures.begin() + shift + 1, head.begin(), head.end());
        return 1;
    }
    // 同じ位置・同じ長さのダミーの小節がもうあれば、音符を重ねる
    for (size_t i = 0; i < area.size(); ++i) {
        if (std::abs(area[i].first - offset) < eps && std::abs(area[i].second - length) < eps) {
            auto& target = course->Measures[(size_t)shift + 1 + i];
            for (const auto& n : dummy.Notes) { tja::Document::SetNote(target, n.Num, n.Den, n.Type); }
            target.Resolution = std::max(target.Resolution, dummy.Resolution);
            return 1;
        }
    }
    // 音符の無い埋める小節の中に収まれば、その小節を分けて入れる
    for (size_t i = 0; i < area.size(); ++i) {
        const int m = shift + 1 + (int)i;
        const auto [start, l] = area[i];
        if (!noNotes(m) || offset < start - eps || offset + length > start + l + eps) { continue; }
        std::vector<tja::Measure> parts;
        if (offset - start > eps) { parts.push_back(filler(offset - start)); }
        parts.push_back(std::move(dummy));
        if (start + l - (offset + length) > eps) { parts.push_back(filler(start + l - (offset + length))); }
        // 分けた後ろの小節で、元の小節の後ろの拍子・BPM に戻るよう、次の小節の頭に拍子を書く
        if (m + 1 < count && std::ranges::none_of(course->Measures[(size_t)m + 1].Commands, [](const tja::Command& c) { return c.Num == 0 && tja::StartsWithKey(c.Text, "#MEASURE"); })) {
            course->Measures[(size_t)m + 1].Commands.insert(course->Measures[(size_t)m + 1].Commands.begin(), { 0, 1, "#MEASURE " + EditorFracText(len(m + 1), 1) });
        }
        course->Measures.erase(course->Measures.begin() + m);
        course->Measures.insert(course->Measures.begin() + m, parts.begin(), parts.end());
        return 1;
    }
    EditorMessage("既にあるダミーノーツと重なるため入れられません (同じ小節なら同じ長さで重ねられます)");
    return -1;
}
