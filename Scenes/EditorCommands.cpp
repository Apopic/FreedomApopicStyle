// 譜面制作: 命令の挿入・編集・削除と、値の入力欄
#include "../Game.hpp"
#include "../Library/JiroNumber.hpp"
#include "../Library/UniformScroll.hpp"

std::string Game::EditorCommandKey(const std::string& text) {
    const std::string_view t = tja::Trim(text);
    std::string key(t.substr(0, t.find_first_of(" \t")));
    for (auto& c : key) { c = (char)std::toupper((unsigned char)c); }
    return key;
}

void Game::EditorBeginDeleteCommands() {
    auto* course = EditorCourse();
    if (course == nullptr) { return; }
    // 範囲を選んでいなければ譜面全体 (このコース) の命令が対象
    const bool whole = !Editor.Selecting;
    int from = 0, to = (int)course->Measures.size() - 1;
    if (!whole) { const auto [a, b] = EditorSelection(); from = a.Measure; to = b.Measure; }
    std::vector<std::pair<std::string, int>> kinds;
    int total = 0;
    for (int m = from; m <= to && m < (int)course->Measures.size(); ++m) {
        for (const auto& c : course->Measures[m].Commands) {
            if (!whole && !EditorInSelection(m, c.Num, c.Den)) { continue; }
            const std::string key = EditorCommandKey(c.Text);
            auto it = std::ranges::find(kinds, key, &std::pair<std::string, int>::first);
            if (it == kinds.end()) { kinds.push_back({ key, 1 }); } else { ++it->second; }
            ++total;
        }
    }
    if (total == 0) { EditorMessage(whole ? "命令がありません" : "選んだ範囲に命令がありません"); return; }
    std::vector<std::string> choices{ "すべて (" + std::to_string(total) + " 個)" };
    for (const auto& [key, n] : kinds) { choices.push_back(key + " (" + std::to_string(n) + " 個)"); }
    EditorBeginFields(whole ? "譜面全体の命令を消す (←→ で種類を選ぶ)" : "範囲の命令を消す (←→ で種類を選ぶ)", { { "消す命令", choices.front(), choices } }, [this, kinds, choices, whole](const auto& values) {
        const auto it = std::ranges::find(choices, values.empty() ? std::string() : values[0]);
        const size_t index = it == choices.end() ? 0 : (size_t)(it - choices.begin());
        EditorDeleteCommandsInSelection(index == 0 ? std::string() : kinds[index - 1].first, whole);
    });
}

void Game::EditorDeleteCommandsInSelection(const std::string& key, bool whole) {
    auto* course = EditorCourse();
    if (course == nullptr || (!whole && !Editor.Selecting)) { return; }
    int from = 0, to = (int)course->Measures.size() - 1;
    if (!whole) { const auto [a, b] = EditorSelection(); from = a.Measure; to = b.Measure; }
    auto target = [&](int m, const tja::Command& c) { return (whole || EditorInSelection(m, c.Num, c.Den)) && (key.empty() || EditorCommandKey(c.Text) == key); };
    int count = 0;
    bool measureCommand = false;
    for (int m = from; m <= to && m < (int)course->Measures.size(); ++m) {
        for (const auto& c : course->Measures[m].Commands) {
            if (target(m, c)) { ++count; measureCommand |= EditorCommandKey(c.Text) == "#MEASURE"; }
        }
    }
    if (count == 0) { EditorMessage("消す命令がありません"); return; }
    const std::vector<EditorFrac> before = measureCommand ? EditorMeasureFracs() : std::vector<EditorFrac>{};
    EditorChange();
    for (int m = from; m <= to && m < (int)course->Measures.size(); ++m) {
        std::erase_if(course->Measures[m].Commands, [&](const tja::Command& c) { return target(m, c); });
    }
    if (measureCommand) { EditorKeepNotePositions(before); }
    const std::string where = whole ? "譜面全体の" : "範囲の";
    EditorMessage((key.empty() ? where + "命令を " : where + " " + key + " を ") + std::to_string(count) + " 個消しました (Ctrl+Z で戻せます)");
}

auto Game::EditorMeasureFracs() -> std::vector<EditorFrac> {
    ++Editor.Revision;      // 小節の長さの記録を作り直させる
    std::vector<EditorFrac> out;
    if (const auto* course = EditorCourse()) {
        for (int m = 0; m < (int)course->Measures.size(); ++m) { out.push_back(EditorTimingAt(m).Measure); }
    }
    return out;
}

void Game::EditorKeepNotePositions(const std::vector<EditorFrac>& before) {
    auto* course = EditorCourse();
    if (course == nullptr) { return; }
    const std::vector<EditorFrac> after = EditorMeasureFracs();
    // 長さを整数の分数にする (小数の #MEASURE も 10 倍ずつして整数に)。負や 0 の長さ (逆走などのギミック) は扱わない
    auto rational = [](const EditorFrac& f, int64_t& n, int64_t& d) {
        double num = f.Num, den = f.Den;
        for (int i = 0; i < 6 && (std::abs(num - std::round(num)) > 1e-9 || std::abs(den - std::round(den)) > 1e-9); ++i) { num *= 10; den *= 10; }
        n = (int64_t)std::llround(num); d = (int64_t)std::llround(den);
        if (d < 0) { n = -n; d = -d; }
        if (n <= 0 || d <= 0) { return false; }
        tja::Reduce(n, d);
        return true;
    };
    // 小節ごとの位置の倍率 (= 前の長さ / 新しい長さ)。変わらない小節・長さが負や 0 の小節は 0
    const int n = (int)std::min(before.size(), after.size());
    std::vector<std::pair<int64_t, int64_t>> factors((size_t)n, { 0, 0 });
    for (int m = 0; m < n; ++m) {
        int64_t bn = 1, bd = 1, an = 1, ad = 1;
        if (!rational(before[(size_t)m], bn, bd) || !rational(after[(size_t)m], an, ad) || bn * ad == an * bd) { continue; }
        factors[(size_t)m] = { bn * ad, bd * an };
    }
    // 音符・命令の小節の中の位置に倍率を掛ける: 拍の位置 (音符の間隔・命令の位置) はそのままで、
    // 伸ばした分は右に空きができ、縮めて小節の終わりからはみ出した音符・命令は消す (#MEASURE は消さずに小節の終わりに置く)
    int removed = 0;
    for (int m = 0; m < n; ++m) {
        const auto [mulN, mulD] = factors[(size_t)m];
        if (mulN == 0) { continue; }
        if (mulN > mulD && !Config.EditorKeepSpacingOnShrink) { continue; }     // 縮める: 「縮めても間隔を保つ」が OFF なら小節に合わせて縮める
        auto& measure = course->Measures[(size_t)m];
        for (auto& x : measure.Notes) { x.Num *= mulN; x.Den *= mulD; tja::Reduce(x.Num, x.Den); }
        for (auto& x : measure.Commands) {
            x.Num *= mulN; x.Den *= mulD; tja::Reduce(x.Num, x.Den);
            if (x.Num > x.Den && tja::StartsWithKey(x.Text, "#MEASURE")) { x.Num = 1; x.Den = 1; }
        }
        removed += (int)std::erase_if(measure.Notes, [](const tja::Note& x) { return x.Num >= x.Den; });
        removed += (int)std::erase_if(measure.Commands, [](const tja::Command& x) { return x.Num > x.Den; });
    }
    ++Editor.Revision;
    if (removed > 0) { EditorMessage("小節を縮めたため、小節の終わりからはみ出した " + std::to_string(removed) + " 個の音符・命令を消しました (Ctrl+Z で戻せます)"); }
}

void Game::EditorBeginBpmAnalyze() {
    if (!EditorCourse()) { return; }
    if (!Editor.Selecting) { EditorMessage("BPM を解析する範囲を選んでください (Shift+クリック / Shift+矢印)"); return; }
    EditorBeginFields("範囲の BPM を解析して #BPMCHANGE を入れる", {
        { "許容するずれ (ms)", "5" },
        { "BPM の丸め", "小数第 2 位", { "整数", "小数第 1 位", "小数第 2 位", "小数第 3 位" } },
        { "入れる位置", "拍ごと (小節の途中も)", { "拍ごと (小節の途中も)", "小節の頭だけ" } },
    }, [this](const auto& values) {
        double tolerance = 0;
        const std::string text = values.empty() ? std::string() : std::string(tja::Trim(values[0]));
        const auto result = fast_float::from_chars(text.data(), text.data() + text.size(), tolerance);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || !std::isfinite(tolerance) || tolerance < 0) { EditorMessage("ずれは 0 以上の数 (ミリ秒) で入れてください"); return; }
        const std::string rounding = values.size() > 1 ? values[1] : std::string();
        const bool perBeat = values.size() <= 2 || values[2] != "小節の頭だけ";
        EditorAnalyzeBpm(std::max(tolerance, 0.5), rounding == "整数" ? 0 : rounding == "小数第 1 位" ? 1 : rounding == "小数第 3 位" ? 3 : 2, perBeat);
    });
}

// 範囲の小節の頭が音源のどこにあるかを 1 小節ずつ求め、譜面の小節の頭が音源から tolerance (ms) 以上ずれる所でだけ #BPMCHANGE を入れる。
// 入れる BPM は、次の小節の頭がちょうど音源の頭に来る値にする (差の小さい変化を見送っても、ずれが積み重ならない)
void Game::EditorAnalyzeBpm(double tolerance, int digits, bool perBeat) {
    auto* course = EditorCourse();
    if (course == nullptr || !Editor.Selecting) { return; }
    const auto [a, b] = EditorSelection();
    const int count = (int)course->Measures.size();
    const int first = std::clamp(a.Measure, 0, count - 1), last = std::clamp(b.Measure, first, count - 1);
    // 範囲の小節の拍数と、範囲の始まりの BPM・時刻
    std::vector<double> beats;
    for (int m = first; m <= last; ++m) { beats.push_back(EditorTimingAt(m).Measure.Value() * 4); }
    const double initial = EditorTimingAt(first).Bpm;
    if (!(initial > 0) || std::ranges::any_of(beats, [](double v) { return !(v > 0); })) { EditorMessage("負の BPM・拍子 (逆走などのギミック) を含む範囲は解析できません"); return; }
    const auto& timeline = EditorTimelineCached();
    if (first >= (int)timeline.Measures.size() || timeline.Measures[(size_t)first].Map.empty()) { EditorMessage("範囲の時刻を求められませんでした"); return; }
    const double offset = std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str());
    const double start = timeline.Measures[(size_t)first].Map.front().second / 1000.0 - offset;
    auto [mono, rate] = EditorReadMono();
    if (mono.empty()) { return; }
    if (start < 0 || start * rate >= (double)mono.size()) { EditorMessage("範囲の始まりが音源の外にあります"); return; }
    // 小節ごとの拍の頭の時刻 (小節の頭だけの時は、小節の頭と終わりの 2 点)
    auto points = tempo::TrackBeatTimes(mono.data(), mono.size(), rate, start, beats, initial);
    if (points.size() != beats.size()) { EditorMessage("BPM を解析できませんでした"); return; }
    if (!perBeat) { for (auto& p : points) { p = { p.front(), p.back() }; } }
    // 範囲の後ろの小節が今まで使っていた BPM (範囲の BPM を変えても、後ろは元の BPM に戻す)
    const bool hasNext = last + 1 < count;
    const double nextBpm = hasNext ? EditorTimingAt(last + 1).Bpm : 0;
    const bool nextHasOwn = hasNext && std::ranges::any_of(course->Measures[(size_t)(last + 1)].Commands, [](const tja::Command& c) { return c.Num == 0 && tja::StartsWithKey(c.Text, "#BPMCHANGE"); });
    EditorChange();
    for (int m = first; m <= last; ++m) {
        std::erase_if(course->Measures[(size_t)m].Commands, [](const tja::Command& c) { return tja::StartsWithKey(c.Text, "#BPMCHANGE"); });
    }
    ++Editor.Revision;
    double current = EditorTimingAt(first).Bpm;     // 範囲に入る時の BPM (範囲の #BPMCHANGE を消した後)
    const double scale = std::pow(10.0, digits), tol = tolerance / 1000.0;
    double chart = points.front().front(), lowest = 1e9, highest = 0, worst = 0;
    int inserted = 0;
    for (size_t i = 0; i < beats.size(); ++i) {
        const auto& p = points[i];
        int64_t rn = 1, rd = 1;
        if (!EditorToRational(EditorTimingAt(first + (int)i).Measure, rn, rd)) { rn = rd = 1; }
        // 区切り j の拍の位置 (小節の頭だけの時は 0 と小節の終わり)
        auto beatAt = [&](size_t j) { return p.size() == 2 ? (j == 0 ? 0.0 : beats[i]) : std::min((double)j, beats[i]); };
        for (size_t j = 0; j + 1 < p.size(); ++j) {
            const double length = beatAt(j + 1) - beatAt(j);
            double next = chart + length * 60 / current;
            if (std::abs(next - p[j + 1]) > tol && p[j + 1] > chart && length > 0) {
                // 次郎が読める 7 文字に収めた値 (書いた値で以降の時刻を計算する)
                const double v = std::strtod(JiroBpm(std::round(length * 60 / (p[j + 1] - chart) * scale) / scale).c_str(), nullptr);
                if (v > 0 && std::abs(v - current) > 1e-9) {
                    // 小節の中の位置 = 拍 / (拍子 × 4) = j × rd / (4 × rn)
                    int64_t num = (int64_t)std::llround(beatAt(j)) * rd, den = 4 * rn;
                    tja::Reduce(num, den);
                    tja::Document::AddCommand(course->Measures[(size_t)first + i], num, den, "#BPMCHANGE " + JiroBpm(v));
                    current = v;
                    next = chart + length * 60 / current;
                    ++inserted;
                }
            }
            lowest = std::min(lowest, current); highest = std::max(highest, current);
            worst = std::max(worst, std::abs(next - p[j + 1]));
            chart = next;
        }
    }
    if (hasNext && !nextHasOwn && std::abs(current - nextBpm) > 1e-9) {
        tja::Document::AddCommand(course->Measures[(size_t)last + 1], 0, 1, "#BPMCHANGE " + JiroBpm(nextBpm));
    }
    ++Editor.Revision;
    const std::string range = "小節 " + std::to_string(first + 1) + "～" + std::to_string(last + 1) + " (BPM " + EditorNum(lowest) + "～" + EditorNum(highest)
        + "・小節の頭のずれ 最大 " + FormatNumber(worst * 1000, 1) + "ms)";
    EditorMessage(inserted > 0 ? range + ": " + std::to_string(inserted) + " か所に #BPMCHANGE を入れました (目安なので、疑似再生かテストプレイで確かめてください)"
        : range + ": ずれが " + EditorNum(tolerance) + "ms を超える所はありませんでした");
}

auto Game::EditorCommandRects() -> std::vector<EditorCommandHit> {
    std::vector<EditorCommandHit> out;
    const auto* course = EditorCourse();
    if (course == nullptr) { return out; }
    const FontData& sfont = EditorFont();
    for (int row = 0; row < EditorRows; ++row) {
        const int m = EditorRowMeasure(row);
        if (m < 0 || m >= (int)course->Measures.size()) { break; }
        if (EditorFoldAt(m)) { continue; }      // 折りたたんだ行には命令を出さない
        const UIRect lane = EditorLane(row);
        const float top = lane.T - (sfont.Size + 3.0f) * 3.0f - 2.0f;
        const auto& cmds = course->Measures[m].Commands;
        float lastright = -1e9f;
        int stack = 0;
        for (int i = 0; i < (int)cmds.size(); ++i) {
            const float x = EditorX(lane, std::min(1.0, (double)cmds[i].Num / cmds[i].Den));
            const float w = std::min(EditorTextWidth(cmds[i].Text) + 12.0f, std::max(120.0f, (lane.R - lane.L) * 0.18f));
            stack = x < lastright ? (stack + 1) % 3 : 0;
            const float y = top + stack * (sfont.Size + 3.0f);
            out.push_back({ m, i, { x, y, x + w, y + sfont.Size + 2.0f } });
            lastright = x + w;
        }
    }
    return out;
}

void Game::EditorBeginEdit(std::string label, std::string initial, std::function<void(const std::string&)> done) {
#ifndef __ANDROID__
    if (Editor.Editing) { sys::EndTextInput(Editor.EditHandle); Editor.Editing = false; }     // 入力中にもう 1 つ開いても前のハンドルを残さない
    Editor.EditHandle = sys::BeginTextInput("", (size_t)(1024), false);
    sys::SetTextInputString(Editor.EditHandle, initial.c_str());
    ((void)0);
    sys::SetTextInputFont(EditorFont().Handle);
    Editor.Editing = true;
    Editor.EditLabel = std::move(label);
    Editor.OnEdit = std::move(done);
#else
    bool accepted = false;
    const std::string value = GetInputText(label, initial, &accepted);
    if (accepted) { done(value); }
#endif
}

std::string Game::EditorFieldValue(int index) const {
    const auto& field = Editor.FormFields[index];
#ifndef __ANDROID__
    if (field.Handle != -1) { return sys::TextInputString(field.Handle); }
#endif
    return field.Value;
}

void Game::EditorFinishFields(bool apply, std::vector<std::string> values) {
    if (!Editor.FormOpen) { return; }
    if (apply && values.empty()) { for (int i = 0; i < (int)Editor.FormFields.size(); ++i) { values.push_back(EditorFieldValue(i)); } }
    for (auto& field : Editor.FormFields) {
#ifndef __ANDROID__
        if (field.Handle != -1) { sys::EndTextInput(field.Handle); }
#endif
    }
    auto done = std::move(Editor.FormDone);
    Editor.FormFields.clear(); Editor.FormOpen = false;
#ifndef __ANDROID__
    Input::GetInstance().ResyncKeys();
#endif
    if (apply && done) { done(values); }
}

void Game::EditorFocusField(int index) {
    if (Editor.FormFields.empty()) { return; }
    Editor.FormActive = (index + (int)Editor.FormFields.size()) % (int)Editor.FormFields.size();
#ifndef __ANDROID__
    // キーと IME を選んだ欄に向ける (選択肢の欄は入力欄を持たない)
    if (const int handle = Editor.FormFields[(size_t)Editor.FormActive].Handle; handle != -1) { sys::SetActiveTextInput(handle); }
#endif
}

void Game::EditorCycleField(int index, int direction) {
    auto& field = Editor.FormFields[index];
    if (field.Choices.empty()) { return; }
    const auto it = std::ranges::find(field.Choices, field.Value);
    const int n = (int)field.Choices.size(), current = it == field.Choices.end() ? 0 : (int)(it - field.Choices.begin());
    field.Value = field.Choices[(current + direction + n) % n];
}

void Game::EditorBeginFields(std::string title, std::vector<editform::Field> fields, std::function<void(const std::vector<std::string>&)> done) {
    EditorFinishFields(false);
    EditorStopPreview();
    Editor.FormTitle = std::move(title); Editor.FormFields = std::move(fields); Editor.FormDone = std::move(done); Editor.FormOpen = true;
#ifndef __ANDROID__
    for (auto& field : Editor.FormFields) {
        if (!field.Choices.empty()) { continue; }
        field.Handle = sys::BeginTextInput("", (size_t)(1024), false);
        if (field.Handle == -1) { EditorFinishFields(false); EditorMessage("入力欄を作れませんでした"); return; }
        sys::SetTextInputString(field.Handle, field.Value.c_str());
    }
    sys::SetTextInputFont(EditorFont().Handle);
    EditorFocusField(0); Input::GetInstance().ResyncKeys();
#else
    json schema = json::array();
    for (const auto& field : Editor.FormFields) { schema.push_back({ { "label", field.Label }, { "value", field.Value }, { "choices", field.Choices } }); }
    if (!AndroidCallTwoStrings("StartEditorFields", Editor.FormTitle, schema.dump())) { EditorFinishFields(false); EditorMessage("入力画面を開けませんでした"); }
#endif
}

void Game::EditorBeginGradient() {
    if (!Editor.Selecting) { EditorMessage("グラデーションは範囲を選んでから開いてください"); return; }
    EditorBeginFields("範囲選択のグラデーション", {
        { "命令", "#SCROLL", { "#SCROLL", "#BPMCHANGE", "#DELAY" } }, { "開始値", "1" }, { "終了値", "2" },
        { "曲線", "linear", { "linear", "sine", "quad", "cubic", "quart", "quint", "expo", "circ", "back", "elastic", "bounce" } },
        { "向き", "in", { "in", "out", "inout", "outin" } }, { "適用先", "音符ごと", { "音符ごと", "小節ごと" } }
    }, [this](const auto& v) { EditorInsertCommand(v[0] + " " + v[1] + ">" + v[2] + " " + v[3] + " " + v[4] + (v[5] == "小節ごと" ? " bar" : "")); });
}

void Game::EditorUniformScroll(double visualBpm) {
    auto* course = EditorCourse();
    if (!course || !Editor.Selecting) { EditorMessage("見た目BPMの統一は範囲を選んでから開いてください"); return; }
    const auto [a,b] = EditorSelection();
    try {
        auto result = uniformscroll::Apply(*course, tja::Document::GetValue(Editor.Doc.Header,"BPM"),
            {a.Measure,a.Num,a.Den}, {b.Measure,std::min(b.Num+1,b.Den),b.Den}, visualBpm);
        auto proposed = Editor.Doc;
        proposed.Courses[Editor.Course] = std::move(result);
        proposed.Write();
        EditorChange(); Editor.Doc = std::move(proposed);
        EditorMessage("範囲の見た目BPMを " + EditorNum(visualBpm) + " に統一しました (Ctrl+Zで戻せます)");
    } catch (const std::exception& e) { EditorMessage(e.what()); }
}

void Game::EditorBeginUniformScroll() {
    if (!Editor.Selecting) { EditorMessage("見た目BPMの統一は範囲を選んでから開いてください"); return; }
    const auto [a,b] = EditorSelection();
    std::string initial = EditorCommandBefore(a.Measure,a.Num,a.Den,"#BPMCHANGE");
    double bpm = initial.empty() ? std::atof(tja::Document::GetValue(Editor.Doc.Header,"BPM").c_str()) : EditorCommandValue(initial,10);
    const auto scroll = EditorCommandBefore(a.Measure,a.Num,a.Den,"#SCROLL");
    if (!scroll.empty()) bpm *= EditorCommandValue(scroll,7);
    if (!std::isfinite(bpm) || bpm <= 0) bpm = 120;
    EditorBeginFields("範囲選択の見た目BPMを統一 (#SCROLL)", {{"見た目BPM (BPM × SCROLL)",EditorNum(bpm)}}, [this](const auto& values) {
        try { EditorUniformScroll(uniformscroll::Bpm(values.front())); }
        catch (const std::exception& e) { EditorMessage(e.what()); }
    });
}

void Game::EditorEditCommandValues(const std::string& text, std::function<void(const std::string&)> done) {
    const auto command = editform::SplitCommand(text);
    if (command.Fields.empty() || command.Fields.size() > 12) { EditorBeginEdit("命令を編集", text, std::move(done)); return; }
    if (command.Key == "#MEASURE") {
        // #MEASURE: 小節を縮める時に音符の間隔を保つか (設定に残す)。伸ばす時はいつも保つ
        auto fields = command.Fields;
        fields.push_back({ "縮めても間隔を保つ", Config.EditorKeepSpacingOnShrink ? "ON" : "OFF", { "OFF", "ON" } });
        EditorBeginFields(command.Key + " の値 (縮めても間隔を保つ ON: はみ出した音符は消す)", std::move(fields), [this, command, done = std::move(done)](const auto& values) {
            if (values.empty()) { return; }
            const bool keep = values.back() == "ON";
            if (keep != Config.EditorKeepSpacingOnShrink) { Config.EditorKeepSpacingOnShrink = keep; Config.Write(); }
            done(command.Join(std::vector<std::string>(values.begin(), values.end() - 1)));
        });
        return;
    }
    EditorBeginFields(command.Key + " の値", command.Fields, [command, done = std::move(done)](const auto& values) { done(command.Join(values)); });
}

void Game::EditorEditGimmickField(int index) {
    std::vector<editform::Field> fields;
    std::istringstream names(EditorGimmicks()[index].Params), defaults(EditorGimmicks()[index].Default);
    std::string label, value;
    while (defaults >> value) { if (!(names >> label)) { label = "値"; } fields.push_back({ label, value }); }
    // 慣性移動の BPM は、カーソルの位置の BPM を最初に入れておく
    if ((index == 16 || index == 17) && !fields.empty()) { fields[0].Value = EditorNum(EditorTimingAt(Editor.CursorMeasure).Bpm); }
    EditorBeginFields(EditorGimmicks()[index].Name, std::move(fields), [this, index](const auto& values) {
        std::string params;
        for (const auto& v : values) { if (tja::Trim(v).empty()) { EditorMessage("値を入力してください"); return; } params += (params.empty() ? "" : " ") + v; }
        EditorInsertGimmick(index, params);
    });
}

const std::vector<std::pair<std::string, std::string>>& Game::EditorCommandTemplates() {
    static const std::vector<std::pair<std::string, std::string>> list = {
        { "#BPMCHANGE", "#BPMCHANGE 120" }, { "#SCROLL", "#SCROLL 1" }, { "#MEASURE", "#MEASURE 4/4" }, { "#DELAY", "#DELAY 0.5" },
        { "#GOGOSTART", "#GOGOSTART" }, { "#GOGOEND", "#GOGOEND" }, { "#BARLINEOFF", "#BARLINEOFF" }, { "#BARLINEON", "#BARLINEON" },
        { "#SECTION", "#SECTION" }, { "#BRANCHSTART", "#BRANCHSTART p,80,90" }, { "#N", "#N" }, { "#E", "#E" }, { "#M", "#M" },
        { "#BRANCHEND", "#BRANCHEND" }, { "#LEVELHOLD", "#LEVELHOLD" }, { "自由入力…", "#" },
        { "グラデーション…", "#SCROLL 1>2 linear in" },
        { "見た目BPMを統一…", "uniform-scroll" },
    };
    return list;
}

std::string Game::EditorCommandBefore(int measure, int64_t num, int64_t den, std::string_view key) {
    const auto* course = EditorCourse();
    if (course == nullptr) { return {}; }
    std::string last;
    for (int m = 0; m <= measure && m < (int)course->Measures.size(); ++m) {
        for (const auto& c : course->Measures[m].Commands) {
            if (m == measure && tja::ComparePos(c.Num, c.Den, num, den) > 0) { break; }
            if (tja::StartsWithKey(c.Text, key)) { last = c.Text; }
        }
    }
    return last;
}

void Game::EditorBalloonPlaced(int measure, int64_t num, int64_t den, bool inserted) {
    auto* course=EditorCourse(); if (!course) return;
    int ordinal=0;
    for (int m=0;m<=measure;++m) for (const auto& n:course->Measures[m].Notes)
        if ((n.Type=='7'||n.Type=='9') && (m<measure||tja::ComparePos(n.Num,n.Den,num,den)<0)) ++ordinal;
    std::vector<std::string> counts; std::string value;
    std::istringstream input(tja::Document::GetValue(course->Header,"BALLOON"));
    while(std::getline(input,value,',')) counts.push_back(std::string(tja::Trim(value)));
    while((int)counts.size()<ordinal) counts.push_back("5");
    if(inserted) counts.insert(counts.begin()+ordinal,"5");
    while((int)counts.size()<=ordinal) counts.push_back("5");
    const int c=Editor.Course;
    auto write=[this,c](const auto& list) { std::string joined; for(const auto& v:list){if(!joined.empty())joined+=",";joined+=v;} tja::Document::SetValue(Editor.Doc.Courses[c].Header,"BALLOON",joined); ++Editor.Revision; Editor.Dirty=true; };
    write(counts);
    EditorBeginFields("風船の打数",{{"打数 (1以上)",counts[ordinal]}},[this,c,ordinal,counts,write](const auto& values) mutable {
        int hits=0; const auto text=tja::Trim(values.front()); const auto p=std::from_chars(text.data(),text.data()+text.size(),hits);
        if(p.ec!=std::errc()||p.ptr!=text.data()+text.size()||hits<1||hits>1000000){EditorMessage("打数は1～1000000の整数で指定してください (元の打数を維持)");return;}
        if(c>=(int)Editor.Doc.Courses.size())return;
        counts[ordinal]=std::to_string(hits);write(counts);EditorMessage("風船の打数を設定しました");
    });
}

void Game::EditorInsertCommand(const std::string& text) {
    const std::string t(strtrim(text));
    if (t.empty() || t == "#") { return; }
    auto* course = EditorCourse();
    if (course == nullptr) { return; }
    // #MEASURE で小節の長さを変える時は、音符の拍の位置を変えずに小節の長さだけを変える
    const bool measureCommand = tja::StartsWithKey(t, "#MEASURE");
    const std::vector<EditorFrac> measureBefore = measureCommand ? EditorMeasureFracs() : std::vector<EditorFrac>{};
    // グラデーション: 値を「始まり>終わり」と書くと、範囲の音符ごと (後ろに「小節」と書くと小節線ごと) に、値を少しずつ変えて入れる
    //   例: #SCROLL 1>3 (音符ごと)、#BPMCHANGE 120>240 小節 (小節線ごと)
    if (const size_t gt = t.find('>'); gt != std::string::npos && (tja::StartsWithKey(t, "#SCROLL") || tja::StartsWithKey(t, "#BPMCHANGE") || tja::StartsWithKey(t, "#DELAY"))) {
        if (!Editor.Selecting) { EditorMessage("グラデーションは範囲を選んでから入れてください (Shift+クリック / Shift+矢印)"); return; }
        const size_t sp = t.find_first_of(" \t");
        if (sp == std::string::npos || sp > gt) { EditorMessage("「#SCROLL 1>3」のように 命令 始まり>終わり で書いてください"); return; }
        const std::string key = t.substr(0, sp);
        std::string rest(strtrim(std::string_view(t).substr(sp)));
        bool bars = false;
        ease::Base easingBase = ease::Base::In;      // 書かなければ linear in (等間隔に変える)
        ease::Line easingLine = ease::Line::Linear;
        if (const size_t w = rest.find_first_of(" \t"); w != std::string::npos) {
            const std::string opt(strtrim(std::string_view(rest).substr(w)));
            std::istringstream options(opt);
            std::string token;
            while (options >> token) {
                token = ToLower(token);
                if (token == "小節" || token == "小節線" || token == "bar" || token == "measure") { bars = true; }
                else if (token == "in") { easingBase = ease::Base::In; }
                else if (token == "out") { easingBase = ease::Base::Out; }
                else if (token == "inout") { easingBase = ease::Base::InOut; }
                else if (token == "outin") { easingBase = ease::Base::OutIn; }
                else {
                    static const std::pair<const char*, ease::Line> names[] = {
                        { "linear", ease::Line::Linear }, { "sine", ease::Line::Sine }, { "quad", ease::Line::Quad },
                        { "cubic", ease::Line::Cubic }, { "quart", ease::Line::Quart }, { "quint", ease::Line::Quint },
                        { "expo", ease::Line::Expo }, { "circ", ease::Line::Cric }, { "back", ease::Line::Back },
                        { "elastic", ease::Line::Elastic }, { "bounce", ease::Line::Bounce }
                    };
                    auto found = std::ranges::find_if(names, [&](const auto& n) { return token == n.first; });
                    if (found == std::end(names)) { EditorMessage("不明なイージング: " + token); return; }
                    easingLine = found->second;
                }
            }
            rest = rest.substr(0, w);
        }
        const size_t g2 = rest.find('>');
        char* e1 = nullptr; char* e2 = nullptr;
        const std::string s0 = rest.substr(0, g2), s1 = g2 == std::string::npos ? std::string() : rest.substr(g2 + 1);
        const double v0 = std::strtod(s0.c_str(), &e1), v1 = std::strtod(s1.c_str(), &e2);
        if (s0.empty() || s1.empty() || *e1 != '\0' || *e2 != '\0' || !std::isfinite(v0) || !std::isfinite(v1)) { EditorMessage("値が読めません: " + rest); return; }
        const auto [a, b] = EditorSelection();
        // 入れる位置: 範囲の音符 (連打の終わり 8 は除く) か、範囲の中の小節の頭
        std::vector<std::tuple<int, int64_t, int64_t>> points;
        for (int m = a.Measure; m <= b.Measure && m < (int)course->Measures.size(); ++m) {
            if (bars) { if (EditorInSelection(m, 0, 1)) { points.push_back({ m, 0, 1 }); } continue; }
            for (const auto& n : course->Measures[m].Notes) {
                if (n.Type != '8' && EditorInSelection(m, n.Num, n.Den)) { points.push_back({ m, n.Num, n.Den }); }
            }
        }
        if (points.empty()) { EditorMessage(bars ? "範囲に小節の頭がありません" : "範囲に音符がありません"); return; }
        EditorChange();
        for (size_t i = 0; i < points.size(); ++i) {
            const double v = points.size() == 1 ? v0 : v0 + (v1 - v0) * ease::GetEasingRate((double)i / (double)(points.size() - 1), easingBase, easingLine);
            const auto& [m, num, den] = points[i];
            auto& cmds = course->Measures[m].Commands;
            // 同じ位置の同じ命令は置き換える
            std::erase_if(cmds, [&](const tja::Command& c) { return tja::ComparePos(c.Num, c.Den, num, den) == 0 && tja::StartsWithKey(c.Text, key); });
            // 次郎は #BPMCHANGE・#SCROLL の値を 7 文字までしか読まないので収める
            tja::Document::AddCommand(course->Measures[m], num, den, key + " " + JiroBpm(v));
        }
        EditorMessage(key + " を " + EditorNum(v0) + " から " + EditorNum(v1) + " まで、" + std::to_string(points.size()) + (bars ? " 本の小節線" : " 個の音符") + "に入れました");
        return;
    }
    // 範囲を選んでいる時: 範囲の始まりに入れ、範囲の終わり (最後のグリッドの次) で元に戻す命令も入れる
    //   #GOGOSTART → #GOGOEND、#BARLINEOFF → #BARLINEON、#SCROLL / #BPMCHANGE → 範囲の前の値
    if (Editor.Selecting) {
        const auto [a, b] = EditorSelection();
        int64_t en = b.Num + 1, ed = b.Den;     // 終わり = 選んだ最後の位置の 1 グリッド後 (小節の終わりなら 1)
        int em = b.Measure;
        if (en > ed) { en = ed; }
        std::string restore;
        if (tja::StartsWithKey(t, "#GOGOSTART")) { restore = "#GOGOEND"; }
        else if (tja::StartsWithKey(t, "#BARLINEOFF")) { restore = "#BARLINEON"; }
        else if (tja::StartsWithKey(t, "#SCROLL")) {
            restore = EditorCommandBefore(em, en, ed, "#SCROLL");
            if (restore.empty()) { restore = "#SCROLL 1"; }
        }
        else if (tja::StartsWithKey(t, "#BPMCHANGE")) {
            restore = EditorCommandBefore(em, en, ed, "#BPMCHANGE");
            if (restore.empty()) { const auto v = tja::Document::GetValue(Editor.Doc.Header, "BPM"); restore = "#BPMCHANGE " + (v.empty() ? std::string("120") : v); }
        }
        EditorChange();
        tja::Document::AddCommand(course->Measures[a.Measure], a.Num, a.Den, t);
        if (!restore.empty() && em < (int)course->Measures.size()) { tja::Document::AddCommand(course->Measures[em], en, ed, restore); }
        if (measureCommand) { EditorKeepNotePositions(measureBefore); }
        EditorMessage("範囲に命令を入れました: " + t + (restore.empty() ? "" : " … " + restore));
        return;
    }
    const int division=EditorDivOf(Editor.CursorMeasure);
    EditorChange();
    tja::Document::AddCommand(course->Measures[Editor.CursorMeasure], Editor.CursorSlot, division, t);
    if (measureCommand) { EditorKeepNotePositions(measureBefore); }
    ++Editor.Revision;
    EditorMessage("命令を挿入しました: " + t);
}
