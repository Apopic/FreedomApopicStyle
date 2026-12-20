// 譜面制作: 音源・動画の取得と、音源に合わせる処理 (自動推定・音合わせ・長さ)
#include "../Game.hpp"

void Game::EditorFetchSong() {
    std::string link(strtrim(tja::Document::GetValue(Editor.Doc.Header, "SONGURL")));
    if (link.empty()) { EditorMessage("SONGURL に音源の URL を入力してください"); return; }
    std::string wave(strtrim(tja::Document::GetValue(Editor.Doc.Header, "WAVE")));
    if (wave.empty()) {
        // WAVE が空なら「譜面の名前.ogg」に保存する
        wave = PathToU8(Editor.Path.stem()) + ".ogg";
        EditorChange();
        tja::Document::SetValue(Editor.Doc.Header, "WAVE", wave);
    }
    const fs::path target = (Editor.Path.parent_path() / U8ToPath(wave)).lexically_normal();
    std::error_code ec;
    if (fs::exists(target, ec)) { EditorMessage("音源は既にあります: " + PathToU8(target.filename()) + " (取り直す時はファイルを消してから)"); return; }
    SongDownload(link, target);
#ifndef __ANDROID__
    Input::GetInstance().ResyncKeys();
#endif
    PointerPrev.Left = PointerPrev.Right = true;
    EditorMessage(fs::exists(target, ec) ? "音源を保存しました: " + PathToU8(target.filename()) : std::string("音源を保存できませんでした"));
}

void Game::EditorFetchMovie() {
#ifndef __ANDROID__
    std::string link(strtrim(tja::Document::GetValue(Editor.Doc.Header, "MOVIEURL")));
    if (link.empty()) { EditorMessage("MOVIEURL に動画の URL を入力してください"); return; }
    std::string movie(strtrim(tja::Document::GetValue(Editor.Doc.Header, "BGMOVIE")));
    if (movie.empty()) {
        movie = PathToU8(Editor.Path.stem()) + ".avi";
        EditorChange();
        tja::Document::SetValue(Editor.Doc.Header, "BGMOVIE", movie);
    }
    const fs::path target = (Editor.Path.parent_path() / U8ToPath(movie)).lexically_normal();
    std::error_code ec;
    if (fs::exists(target, ec)) { EditorMessage("動画は既にあります: " + PathToU8(target.filename()) + " (取り直す時はファイルを消してから)"); return; }
    MovieDownload(link, target);
    Input::GetInstance().ResyncKeys();
    PointerPrev.Left = PointerPrev.Right = true;
    EditorMessage(fs::exists(target, ec) ? "動画を保存しました: " + PathToU8(target.filename()) : std::string("動画を保存できませんでした"));
#endif
}

std::pair<std::vector<float>, int> Game::EditorReadMono() {
    const std::string wave(strtrim(tja::Document::GetValue(Editor.Doc.Header, "WAVE")));
    const fs::path path = (Editor.Path.parent_path() / U8ToPath(wave)).lexically_normal();
    std::error_code ec;
    if (wave.empty() || !fs::is_regular_file(path, ec)) { EditorMessage("WAVE の音源が見つかりません (ヘッダーで音源を指定してください)"); return {}; }
    // 音源をデコードし (mp3 の前後の無音を除く)、解析は別スレッドで行う
    const auto pcm = LoadAlignedPcm(PathToU8(path));
    if (!pcm) { EditorMessage("音源を読み込めませんでした"); return {}; }
    const int channels = pcm->Channels;
    std::vector<float> mono;
    if (pcm->Frames() > 0 && channels > 0) {
        mono = tempo::PrepareMono((size_t)pcm->Frames(), channels, [&](size_t frame, int channel) { return pcm->Samples[frame * channels + channel]; });
    }
    if (mono.empty()) { EditorMessage("この音源の形式は解析できません"); return {}; }
    return { std::move(mono), pcm->Rate };
}

void Game::EditorSetDemoStart() {
    if (!EditorCourse()) { return; }
    const auto& timeline = EditorTimelineCached();
    const double chart = timeline.TimeAt(Editor.CursorMeasure, (double)Editor.CursorSlot / EditorDivOf(Editor.CursorMeasure));
    const double offset = std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str());
    const double seconds = chart / 1000.0 - offset;
    if (!std::isfinite(seconds) || seconds < 0) { EditorMessage("現在位置は音源開始前のためDEMOSTARTに設定できません"); return; }
    EditorChange();
    tja::Document::SetValue(Editor.Doc.Header, "DEMOSTART", EditorNum(seconds));
    EditorMessage("DEMOSTART: " + FormatNumber(seconds, 3) + " 秒 (" + std::to_string(Editor.CursorMeasure + 1) + " 小節目 / グリッド " + std::to_string(Editor.CursorSlot) + ")");
}

void Game::EditorApplyWaveAlign(const std::vector<audioalign::Onset>& onsets, double toleranceMs) {
    auto* course = EditorCourse();
    if (!course || onsets.empty()) { EditorMessage("補正に使える打音が見つかりませんでした"); return; }
    const auto& timeline = EditorTimelineCached();
    double last = -std::numeric_limits<double>::infinity();
    for (const auto& measure : timeline.Measures) for (const auto& point : measure.Map) {
        if (!std::isfinite(point.second) || point.second < last - 1e-6) { EditorMessage("分岐・逆走・負のDELAYを含むコースの波形補正には対応していません"); return; }
        last = point.second;
    }
    const double offset = std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str());
    struct Source { int Measure; tja::Note Note; };
    std::vector<Source> sources;
    std::vector<double> times;
    std::vector<bool> movable;
    for (int m = 0; m < (int)course->Measures.size(); ++m) for (const auto& note : course->Measures[m].Notes) {
        const double time = timeline.TimeAt(m, (double)note.Num / note.Den) / 1000.0 - offset;
        sources.push_back({ m, note }); times.push_back(time);
        movable.push_back(time >= 0 && note.Type >= '1' && note.Type <= '4' && (!Editor.Selecting || EditorInSelection(m, note.Num, note.Den)));
    }
    const auto snapped = audioalign::Snap(times, movable, onsets, toleranceMs / 1000.0);
    auto proposed = Editor.Doc;
    auto& target = proposed.Courses[Editor.Course];
    struct Pending { tja::Note Note; double Position; bool Move; size_t Source; };
    std::vector<std::vector<Pending>> pending(target.Measures.size());
    std::vector<bool> touched(target.Measures.size(), false);
    int changed = 0;
    for (size_t i = 0; i < sources.size(); ++i) {
        int measure = sources[i].Measure;
        auto note = sources[i].Note;
        double desired = (double)note.Num / note.Den;
        bool move = false;
        if (movable[i] && std::abs(snapped[i] - times[i]) > 0.001) {
            int destination = 0; double position = 0;
            if (timeline.PosAt((snapped[i] + offset) * 1000.0, destination, position)) {
                if (destination >= 0 && destination < (int)pending.size()) {
                    touched[measure] = touched[destination] = true;
                    measure = destination; desired = position; move = true;
                }
            }
        }
        pending[measure].push_back({note, desired, move, i});
    }
    for (int m = 0; m < (int)target.Measures.size(); ++m) {
        if (!touched[m]) continue;
        auto& measure = target.Measures[m];
        auto& notes = pending[m];
        std::vector<double> positions;
        std::vector<size_t> indices;
        int64_t fixed = 1;
        auto include = [&](int64_t den) {
            constexpr int64_t limit = 1024 * 1024;
            if (den <= 0 || den > limit || fixed / std::gcd(fixed, den) > limit / den) return false;
            fixed = fixed / std::gcd(fixed, den) * den; return true;
        };
        for (const auto& c : measure.Commands) if (c.Num < c.Den && !include(c.Den)) { EditorMessage("命令の分割数が保存上限を超えています"); return; }
        for (size_t j = 0; j < notes.size(); ++j) {
            if (notes[j].Move) { positions.push_back(notes[j].Position); indices.push_back(j); }
            else if (!include(notes[j].Note.Den)) { EditorMessage("音符の分割数が保存上限を超えています"); return; }
        }
        const auto fit = audioalign::FitGrid(positions, fixed,
            [&](double pos) { return timeline.TimeAt(m, pos); },
            [&](size_t i, int64_t num, int64_t den) {
                if (Editor.Selecting && !EditorInSelection(m, num, den)) return false;
                for (size_t j = 0; j < notes.size(); ++j) if (!notes[j].Move) {
                    const auto& n = notes[j].Note;
                    const int cmp = tja::ComparePos(num, den, n.Num, n.Den);
                    if ((j < indices[i] && cmp <= 0) || (j > indices[i] && cmp >= 0)) return false;
                }
                return true;
            });
        if (!fit) { EditorMessage("精度・音符の順序・選択範囲を保てるグリッドがないため適用しませんでした"); return; }
        for (size_t i = 0; i < indices.size(); ++i) {
            auto& entry = notes[indices[i]];
            entry.Note.Num = fit->Slots[i]; entry.Note.Den = fit->Division;
            tja::Reduce(entry.Note.Num, entry.Note.Den);
            const auto& original = sources[entry.Source];
            if (m != original.Measure || tja::ComparePos(entry.Note.Num,entry.Note.Den,original.Note.Num,original.Note.Den) != 0) ++changed;
        }
        measure.Resolution = 1;
        measure.Notes.clear();
        for (const auto& entry : notes) measure.Notes.push_back(entry.Note);
    }
    for (auto& measure : target.Measures) {
        std::stable_sort(measure.Notes.begin(), measure.Notes.end(), [](const auto& a, const auto& b) { return tja::ComparePos(a.Num, a.Den, b.Num, b.Den) < 0; });
        for (size_t i = 1; i < measure.Notes.size(); ++i) {
            const auto& a = measure.Notes[i - 1]; const auto& b = measure.Notes[i];
            if (tja::ComparePos(a.Num, a.Den, b.Num, b.Den) == 0) { EditorMessage("補正先の音符が重なるため適用しませんでした。範囲を狭めて試してください"); return; }
        }
    }
    if (!changed) { EditorMessage("補正範囲内に移動できる音符はありませんでした"); return; }
    try { proposed.Write(); }
    catch (const std::exception&) { EditorMessage("補正後の分割数が保存上限を超えるため適用しませんでした"); return; }
    EditorChange(); Editor.Doc = std::move(proposed); EditorClamp();
    EditorMessage(std::to_string(changed) + " 音を波形の打音へ補正しました (配色・音符数を維持 / Ctrl+Zで戻せます)");
}

void Game::EditorBeginWaveAlign() {
    EditorBeginFields("波形に音符を合わせる (ドン／カッのみ・未選択時はコース全体)",
        { { "補正範囲 (前後ms)", std::to_string(EditorState::DefaultWaveToleranceMs) } }, [this](const auto& values) {
            int tolerance = 0; const auto text = tja::Trim(values.front());
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), tolerance);
            if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size() || tolerance < 10 || tolerance > 1000) { EditorMessage("補正範囲は10～1000msの整数で指定してください"); return; }
            auto [samples, rate] = EditorReadMono();
            if (samples.empty()) { return; }
            EditorStopPreview(); Editor.WaveToleranceMs = tolerance; Editor.WaveAnalyzing = true;
            Editor.WaveTask = std::async(std::launch::async, [samples = std::move(samples), rate] { return audioalign::Detect(samples.data(), samples.size(), rate); });
        });
}

void Game::EditorStartEstimate() {
    if (Editor.Estimating) { return; }
    auto [mono, rate] = EditorReadMono();
    if (mono.empty()) { return; }
    Editor.Estimating = true;
    Editor.EstimateTask = std::async(std::launch::async, [samples = std::move(mono), rate] {
        return tempo::Estimate(samples.data(), samples.size(), rate);
    });
}

void Game::EditorApplyEstimate() {
    const auto& r = Editor.Estimate;
    EditorChange();
    const double bpm = std::abs(r.Bpm - std::round(r.Bpm)) < 1e-6 ? std::round(r.Bpm) : r.Bpm;
    tja::Document::SetValue(Editor.Doc.Header, "BPM", EditorNum(bpm));
    tja::Document::SetValue(Editor.Doc.Header, "OFFSET", EditorNum(-r.FirstDownbeat));
    // 拍子: 4 拍子以外なら各コースの最初の小節に #MEASURE を入れる (前の自動推定の #MEASURE は置き換える)
    for (auto& course : Editor.Doc.Courses) {
        if (course.Measures.empty()) { continue; }
        auto& cmds = course.Measures.front().Commands;
        std::erase_if(cmds, [](const tja::Command& c) { return c.Num == 0 && tja::StartsWithKey(c.Text, "#MEASURE"); });
        if (r.BeatsPerMeasure != 4) {
            tja::Document::AddCommand(course.Measures.front(), 0, 1, "#MEASURE " + std::to_string(r.BeatsPerMeasure) + "/4");
        }
    }
    EditorMessage("BPM " + FormatNumber(bpm, bpm == std::floor(bpm) ? 0 : 2) + " / OFFSET " + FormatNumber(-r.FirstDownbeat, 3) + " / " + std::to_string(r.BeatsPerMeasure) + "/4 にしました (目安なので、テストプレイで確かめてください)");
}

void Game::EditorResizeForAudioLength(double seconds) {
    auto* course = EditorCourse();
    if (!course || course->Measures.empty() || !std::isfinite(seconds) || seconds <= 0) { EditorMessage("音源長を取得できませんでした"); return; }
    const auto& timeline = EditorTimelineCached();
    double target = seconds * 1000 + std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str()) * 1000;
    int estimated = 0;
    double end = 0;
    for (int i = 0; i < (int)timeline.Measures.size(); ++i) {
        const auto& map = timeline.Measures[i].Map;
        if (map.empty()) { return; }
        for (size_t k = 1; k < map.size(); ++k) {
            if (map[k].second < map[k - 1].second) { EditorMessage("逆走や負の DELAY を含むコースでは小節数を推定できません"); return; }
        }
        end = timeline.TimeAt(i, 1);
        if (!estimated && target <= end + 1e-6) { estimated = i + 1; }
    }
    if (!estimated) {
        const auto tail = EditorTimingAt((int)course->Measures.size());
        const double length = 240000 * tail.Measure.Value() / tail.Bpm;
        if (!std::isfinite(length) || length <= 0) { EditorMessage("正の BPM・拍子で小節数を推定してください"); return; }
        const double count = course->Measures.size() + std::ceil((target - end) / length - 1e-9);
        if (!std::isfinite(count) || count > 100000) { EditorMessage("推定小節数が上限 (100000) を超えています"); return; }
        estimated = std::max(1, (int)count);
    }
    int keep = estimated;
    for (int i = (int)course->Measures.size(); i-- > estimated;) {
        if (!course->Measures[i].Notes.empty() || !course->Measures[i].Commands.empty()) { keep = i + 1; break; }
    }
    const int old = (int)course->Measures.size();
    if (keep != old) {
        EditorChange();
        EditorRemapFolds(std::min(keep, old), std::max(old - keep, 0), std::max(keep - old, 0));
        course->Measures.resize(keep); EditorClamp();
    }
    EditorMessage("音源 " + FormatNumber(seconds, 2) + " 秒: 推定 " + std::to_string(estimated) + " 小節 / 適用 " + std::to_string(keep) + " 小節" + (keep > estimated ? " (内容のある小節を保護)" : ""));
}

void Game::EditorFitAudioLength() {
    const auto wave = tja::Document::GetValue(Editor.Doc.Header, "WAVE");
    if (wave.empty()) { EditorMessage("ヘッダーで音源を指定してください"); return; }
    const auto path = (Editor.Path.parent_path() / U8ToPath(wave)).lexically_normal();
    const auto pcm = LoadAlignedPcm(PathToU8(path));
    if (!pcm) { EditorMessage("音源を読み込めませんでした"); return; }
    EditorResizeForAudioLength(pcm->Rate > 0 ? (double)pcm->Frames() / pcm->Rate : 0);
}

std::string Game::EditorWaveValue(const fs::path& audio, const fs::path& chartdir) {
    std::error_code ec;
    auto inside = [&](const fs::path& file, const fs::path& dir) {
        const fs::path rel = fs::weakly_canonical(file, ec).lexically_relative(fs::weakly_canonical(dir, ec));
        return !rel.empty() && *rel.begin() != "..";
    };
    fs::path source = audio;
    if (!inside(audio, GetExecutablePath())) {
        fs::path dest = chartdir / audio.filename();
        // 同じ名前の別のファイルがあれば名前を変える
        for (int n = 2; fs::exists(dest, ec) && fs::file_size(dest, ec) != fs::file_size(audio, ec); ++n) {
            dest = chartdir / (audio.stem().wstring() + L"_" + std::to_wstring(n) + audio.extension().wstring());
        }
        if (!fs::exists(dest, ec)) { fs::copy_file(audio, dest, ec); }
        if (!ec && fs::exists(dest, ec)) {
            source = dest;
            EditorMessage("音源をゲームのフォルダの外から選んだので、譜面のフォルダに複製しました: " + PathToU8(dest.filename()));
        }
        else {
            EditorMessage("音源を譜面のフォルダに複製できませんでした (元の場所を絶対パスで書きます)");
        }
    }
    const fs::path rel = fs::relative(source, chartdir, ec);
    return PathToU8(ec || rel.empty() ? source : rel);
}
