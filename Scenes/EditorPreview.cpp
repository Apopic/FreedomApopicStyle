// 譜面制作: 再生 (時刻の計算・曲の読み込み・速さ・プレビュー)
#include "../Game.hpp"
#include "../Library/EditorLayout.hpp"
#include "../Library/PreviewRoll.hpp"

auto Game::EditorBuildTimeline() -> EditorTimeline {
    EditorTimeline tl;
    const auto* course = EditorCourse();
    if (course == nullptr) { return tl; }
    double bpm = 120;
    if (const auto v = tja::Document::GetValue(Editor.Doc.Header, "BPM"); !v.empty() && std::atof(v.c_str()) != 0) { bpm = std::atof(v.c_str()); }
    const bool jiro = EditorJiroPreviewEnabled();
    // 分岐: ゲームと同じく #N / #E / #M はどれも分岐の頭の時刻から始め、#BRANCHEND の後は
    // 最後に書かれた分岐の続き (次郎形式は最初の分岐の続き) から進める。効果音は分岐ごとに 1 つ (いちばん後に書かれた分岐) だけ鳴らす
    // #N / #E / #M は命令名が完全に一致する時だけ (#MEASURE などを分岐と取り違えない)
    auto isbranch = [](const std::string& t) {
        std::string_view v = tja::Trim(t);
        v = v.substr(0, v.find_first_of(" \t"));
        return v.size() == 2 && v[0] == '#' && (std::toupper((unsigned char)v[1]) == 'N' || std::toupper((unsigned char)v[1]) == 'E' || std::toupper((unsigned char)v[1]) == 'M');
    };
    const size_t count = course->Measures.size();
    std::vector<int> branchof(count, 0), section(count, -1);
    std::vector<int> lastbranch;    // 分岐の区間ごとの、いちばん後に書かれた分岐の番号
    {
        int cur = 0, sec = -1;
        for (size_t i = 0; i < count; ++i) {
            for (const auto& c : course->Measures[i].Commands) {
                if (c.Num != 0) { continue; }
                if (tja::StartsWithKey(c.Text, "#BRANCHSTART")) { ++sec; lastbranch.push_back(0); cur = 0; }
                else if (tja::StartsWithKey(c.Text, "#BRANCHEND")) { cur = 0; }
                else if (isbranch(c.Text) && sec >= 0) { ++cur; lastbranch[sec] = std::max(lastbranch[sec], cur); }
            }
            branchof[i] = cur;
            section[i] = cur > 0 ? sec : -1;
        }
    }
    // 次郎形式で分岐の無いコースは、次郎と同じ整数ミリ秒の切り捨てで時刻を求める (#DELAY による補正もそのまま見える)
    if (jiro && lastbranch.empty()) { tl.Measures = EditorJiroMeasureMaps(); }
    else {
    struct State { double T, Bpm, Ratio, Pending; bool HasPending; };
    double ratio = 1.0, pending = 0, t = 0;
    bool haspending = false;
    State branchstart{}, firstend{};
    int branchseen = 0;
    for (size_t mi = 0; mi < count; ++mi) {
        const auto& m = course->Measures[mi];
        // 小節の頭の分岐の命令 (時刻を戻す・続きを決める)
        for (const auto& c : m.Commands) {
            if (c.Num != 0) { continue; }
            if (tja::StartsWithKey(c.Text, "#BRANCHSTART")) { branchstart = { t, bpm, ratio, pending, haspending }; branchseen = 0; }
            else if (isbranch(c.Text)) {
                if (branchseen == 1) { firstend = { t, bpm, ratio, pending, haspending }; }
                if (branchseen >= 1) { t = branchstart.T; bpm = branchstart.Bpm; ratio = branchstart.Ratio; pending = branchstart.Pending; haspending = branchstart.HasPending; }
                ++branchseen;
            }
            else if (tja::StartsWithKey(c.Text, "#BRANCHEND")) {
                if (jiro && branchseen >= 2) { t = firstend.T; bpm = firstend.Bpm; ratio = firstend.Ratio; pending = firstend.Pending; haspending = firstend.HasPending; }
                branchseen = 0;
            }
        }
        if (haspending) { ratio = pending; haspending = false; }
        for (const auto& c : m.Commands) {
            if (c.Num == 0 && tja::StartsWithKey(c.Text, "#MEASURE")) {
                if (auto f = EditorParseFrac(std::string_view(c.Text).substr(8)); f && f->Den != 0) { ratio = f->Value(); }
            }
        }
        EditorTimeline::Measure out;
        double pos = 0;
        out.Map.push_back({ 0, t });
        auto advance = [&](double to) {
            if (to > pos) { t += (to - pos) * ratio * 240000.0 / bpm; pos = to; out.Map.push_back({ pos, t }); }
        };
        for (const auto& c : m.Commands) {
            const double cp = std::min(1.0, (double)c.Num / std::max<int64_t>(c.Den, 1));
            advance(cp);
            if (tja::StartsWithKey(c.Text, "#BPMCHANGE")) {
                const double v = EditorCommandValue(c.Text, 10);
                if (v != 0 && std::isfinite(v)) { bpm = v; }
            }
            else if (tja::StartsWithKey(c.Text, "#DELAY")) {
                t += EditorCommandValue(c.Text, 6) * 1000.0;
                out.Map.push_back({ pos, t });
            }
            else if (c.Num != 0 && tja::StartsWithKey(c.Text, "#MEASURE")) {
                // 小節の途中の #MEASURE: 次郎形式は次の小節から、そうでなければその位置から (ゲームと同じ)
                if (auto f = EditorParseFrac(std::string_view(c.Text).substr(8)); f && f->Den != 0) {
                    if (jiro) { pending = f->Value(); haspending = true; }
                    else { ratio = f->Value(); }
                }
            }
        }
        advance(1.0);
        tl.Measures.push_back(std::move(out));
    }
    }
    std::vector<int> balloonCounts;
    std::istringstream balloonInput(tja::Document::GetValue(course->Header,"BALLOON"));
    std::string countText;
    while(std::getline(balloonInput,countText,',')) { int hits=5;const auto value=tja::Trim(countText);const auto parsed=std::from_chars(value.data(),value.data()+value.size(),hits);if(parsed.ec!=std::errc{})hits=5;balloonCounts.push_back(std::max(0,hits)); }
    size_t balloonIndex=0,roll=std::numeric_limits<size_t>::max();
    for (int i=0;i<(int)count;++i) {
        const bool visible=!(branchof[i]>0 && section[i]>=0 && section[i]<(int)lastbranch.size() && branchof[i]!=lastbranch[section[i]]);
        for(const auto& n:course->Measures[i].Notes) {
            int hits=0;
            if(n.Type=='7'||n.Type=='9') {
                hits=balloonIndex<balloonCounts.size()?balloonCounts[balloonIndex]:5;++balloonIndex;
                tl.BalloonCounts[{i,n.Num,n.Den}]=hits;
            }
            if(!visible)continue;
            const double time=tl.TimeAt(i,(double)n.Num/std::max<int64_t>(n.Den,1));
            if(n.Type=='8' && roll<tl.Notes.size()) {tl.Notes[roll].End=time;roll=std::numeric_limits<size_t>::max();}
            tl.Notes.push_back({time,n.Type,time,hits});
            if(n.Type=='5'||n.Type=='6'||n.Type=='7'||n.Type=='9')roll=tl.Notes.size()-1;
        }
    }    std::ranges::stable_sort(tl.Notes, {}, &EditorTimeline::Note::Time);
    return tl;
}

auto Game::EditorTimelineCached() -> const EditorTimeline& {
    static constexpr uint64_t invalid = std::numeric_limits<uint64_t>::max();
    if (EditorTimelineRevision == invalid || EditorTimelineRevision != Editor.Revision ||
        EditorTimelineCourse != Editor.Course || EditorTimelineJiro != EditorJiroPreviewEnabled()) {
        EditorTimelineCache = EditorBuildTimeline();
        EditorTimelineRevision = Editor.Revision;
        EditorTimelineCourse = Editor.Course;
        EditorTimelineJiro = EditorJiroPreviewEnabled();
    }
    return EditorTimelineCache;
}

double Game::EditorPreviewNow() const {
    return Editor.PreviewFrom + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Editor.PreviewClock).count() * Editor.PreviewSpeed;
}

void Game::EditorSetPreviewSpeed(int dir) {
    const double* begin = std::begin(EditorSpeeds), * end = std::end(EditorSpeeds);
    const double* it = std::find_if(begin, end, [&](double v) { return v >= Editor.PreviewSpeed - 1e-9; });
    int index = (int)(it - begin);
    if (it == end || std::abs(*it - Editor.PreviewSpeed) > 1e-9) { index = 3; }
    index = std::clamp(index + dir, 0, (int)std::size(EditorSpeeds) - 1);
    EditorApplyPreviewSpeed(EditorSpeeds[index]);
}

void Game::EditorApplyPreviewSpeed(double speed) {
    if(!std::isfinite(speed)||speed<.25||speed>2) { EditorMessage("速度は0.25～2.0で入力してください"); return; }
    if (Editor.Preview) {
        const double now = EditorPreviewNow();
        for(auto& [index,next]:Editor.PreviewRollNext) if(next>now) next=now+(next-now)*speed/Editor.PreviewSpeed;
        Editor.PreviewFrom = now;
        Editor.PreviewClock = std::chrono::steady_clock::now();
    }
    EditorStopSong();
    Editor.PreviewSpeed = speed;
    EditorRequestStretch();
    EditorMessage("再生速度: " + FormatNumber(Editor.PreviewSpeed, 2) + " 倍 (音の高さは変わりません)");
}

int Game::EditorActiveSong() const {
    if (std::abs(Editor.PreviewSpeed - 1.0) < 1e-9) { return Editor.SongHandle; }
    return std::abs(Editor.StretchSpeed - Editor.PreviewSpeed) < 1e-9 ? Editor.StretchHandle : -1;
}

void Game::EditorStopSong() {
    for (int h : { Editor.SongHandle, Editor.StretchHandle }) { if (h != -1) { snd::Stop(h); } }
    Editor.SongStarted = false;
}

void Game::EditorLoadSong() {
    const std::string wave = tja::Document::GetValue(Editor.Doc.Header, "WAVE");
    const fs::path path = wave.empty() ? fs::path() : Editor.Path.parent_path() / U8ToPath(wave);
    if (path == Editor.SongPath) { return; }
    EditorFreeSong();
    Editor.SongPath = path;
    std::error_code ec;
    if (!path.empty() && fs::is_regular_file(path, ec)) {
        // 前後の無音を除いた波形を 1 回だけ作り、再生と速度の変更 (WSOLA) の両方で使う
        if (auto pcm = LoadAlignedPcm(PathToU8(path))) {
            Editor.SongHandle = snd::Create(pcm);
            Editor.SongPcm = pcm->Samples;
            Editor.SongPcmChannels = pcm->Channels;
            Editor.SongPcmRate = pcm->Rate;
            Editor.SongPcmTried = true;
        }
    }
}

void Game::EditorRequestStretch() {
    if (std::abs(Editor.PreviewSpeed - 1.0) < 1e-9 || std::abs(Editor.StretchSpeed - Editor.PreviewSpeed) < 1e-9) { return; }
    if (Editor.StretchTask.valid() && std::abs(Editor.StretchTaskSpeed - Editor.PreviewSpeed) < 1e-9) { return; }
    EditorLoadSong();
    if (Editor.SongPath.empty()) { return; }
    if (!Editor.SongPcmTried) {
        // デコードは 1 回だけ行い、速度を変えるたびに使い回す
        Editor.SongPcmTried = true;
        if (auto pcm = LoadAlignedPcm(PathToU8(Editor.SongPath))) {
            Editor.SongPcm = pcm->Samples;
            Editor.SongPcmChannels = pcm->Channels;
            Editor.SongPcmRate = pcm->Rate;
        }
    }
    if (Editor.SongPcm.empty()) { return; }
    if (Editor.StretchCancel) { *Editor.StretchCancel = true; }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    Editor.StretchCancel = cancel;
    Editor.StretchTaskSpeed = Editor.PreviewSpeed;
    Editor.StretchTask = std::async(std::launch::async, [pcm = &Editor.SongPcm, ch = Editor.SongPcmChannels, rate = Editor.SongPcmRate, speed = Editor.PreviewSpeed, cancel] {
        return tstretch::Wsola(*pcm, ch, rate, speed, cancel.get());
    });
}

void Game::EditorPollStretch() {
    if (!Editor.StretchTask.valid() || Editor.StretchTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { return; }
    std::vector<float> out;
    try { out = Editor.StretchTask.get(); }
    catch (const std::exception& e) { EditorMessage(std::string("速度変更に失敗しました: ") + e.what()); return; }
    if (out.empty() || Editor.SongPcmChannels <= 0) { return; }
    if (Editor.StretchHandle != -1) { snd::Delete(Editor.StretchHandle); Editor.StretchHandle = -1; }
    const int ch = std::min(Editor.SongPcmChannels, 2);
    const int frames = (int)(out.size() / Editor.SongPcmChannels);
    auto stretched = std::make_shared<snd::Pcm>();
    stretched->Channels = ch;
    stretched->Rate = Editor.SongPcmRate;
    stretched->Samples.resize((size_t)frames * ch);
    for (int f = 0; f < frames; ++f) {
        for (int c = 0; c < ch; ++c) { stretched->Samples[(size_t)f * ch + c] = std::clamp(out[(size_t)f * Editor.SongPcmChannels + c], -1.0f, 1.0f); }
    }
    Editor.StretchHandle = snd::Create(stretched);
    Editor.StretchSpeed = Editor.StretchHandle != -1 ? Editor.StretchTaskSpeed : 0;
}

double Game::EditorSongPosition(double charttime) const {
    // ゲームと同じ: 譜面の時刻 c の音は音源の c - OFFSET の位置 (設定の ChartOffset で譜面が遅れ、SongOffset で音源が遅れる)
    const double offset = std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str()) * 1000.0;
    return (charttime - offset + Config.ChartOffset - Config.SongOffset) / Editor.PreviewSpeed;
}

void Game::EditorStopPreview() {
    if (!Editor.Preview) { return; }
    Editor.Preview = false;
    EditorStopSong();
}

void Game::EditorReleaseSong() {
    EditorStopPreview();
    EditorFreeSong();
}

void Game::EditorFreeSong() {
    EditorStopSong();
    if (Editor.StretchCancel) { *Editor.StretchCancel = true; }
    if (Editor.StretchTask.valid()) { Editor.StretchTask.wait(); Editor.StretchTask = {}; }
    if (Editor.SongHandle != -1) { snd::Delete(Editor.SongHandle); Editor.SongHandle = -1; }
    if (Editor.StretchHandle != -1) { snd::Delete(Editor.StretchHandle); Editor.StretchHandle = -1; }
    Editor.StretchSpeed = 0;
    Editor.SongPcm.clear();
    Editor.SongPcm.shrink_to_fit();
    Editor.SongPcmTried = false;
    Editor.SongPath.clear();
}

bool Game::EditorJiroPreviewEnabled() const {
    return Editor.PreviewJiro && tja::Document::GetValue(Editor.Doc.Header, "FASOSUFORMAT").empty();
}

void Game::EditorToggleJiroPreview() {
    if (!Editor.Open) { return; }
    if (!tja::Document::GetValue(Editor.Doc.Header, "FASOSUFORMAT").empty()) {
        EditorMessage("osu! 譜面は絶対時刻を維持するため、次郎形式のプレビューには切り替えません");
        return;
    }
    // 再生中なら現在の譜面位置を、新しいタイムラインの時刻へ引き継ぐ。
    const bool wasPlaying = Editor.Preview;
    int measure = Editor.CursorMeasure;
    double pos = (double)Editor.CursorSlot / EditorDivOf(measure);
    if (wasPlaying) {
        int m = measure; double p = pos;
        if (EditorTimelineCached().PosAt(EditorPreviewNow(), m, p)) { measure = m; pos = p; }
        EditorStopPreview();
    }
    Editor.PreviewJiro = !Editor.PreviewJiro;
    if (wasPlaying) {
        EditorTogglePreview();
        if (Editor.Preview) {
            Editor.PreviewFrom = EditorTimelineCached().TimeAt(measure, pos);
            Editor.PreviewLast = Editor.PreviewFrom;
            Editor.PreviewClock = std::chrono::steady_clock::now();
        }
    }
    EditorMessage(Editor.PreviewJiro ? "次郎形式再生 ON (譜面マップ)" : "次郎形式再生 OFF (譜面マップ)");
}

void Game::EditorTogglePreview() {
    if (Editor.Preview) { EditorStopPreview(); return; }
    if (EditorCourse() == nullptr) { return; }
    const auto& tl = EditorTimelineCached();
    Editor.PreviewFrom = tl.TimeAt(Editor.CursorMeasure, (double)Editor.CursorSlot / EditorDivOf(Editor.CursorMeasure));
    Editor.PreviewLast = Editor.PreviewFrom - 1.0;
    Editor.PreviewRollHits.clear();Editor.PreviewRollNext.clear();Editor.PreviewRollRevision=Editor.Revision;
    Editor.Preview = true;
    Editor.SongStarted = false;
    // 音源 (WAVE) を読み込む。流し始めは EditorUpdatePreview が音源の位置に合わせて行う (OFFSET: 譜面の 0 は音源の -OFFSET 秒)
    EditorLoadSong();
    EditorRequestStretch();
    if (Editor.SongHandle == -1) {
        EditorMessage(Editor.SongPath.empty() ? "WAVE が無いので効果音だけで再生します" : "音源を読み込めないので効果音だけで再生します");
    }
    Editor.PreviewClock = std::chrono::steady_clock::now();
}

void Game::EditorUpdatePreview() {
    EditorPollStretch();
    if (!Editor.Preview) { return; }
    const auto& tl = EditorTimelineCached();
    const double now = EditorPreviewNow();
    // 音源: 音源の範囲に入ったら (速度を変えた音源はできあがった時に) 今の位置から流す
    if (const int song = EditorActiveSong(); song != -1 && !Editor.SongStarted) {
        const double pos = EditorSongPosition(now);
        if (pos >= 0) {
            snd::SetVolume(song, (int)(255 * Config.SongVolume / 100));
            snd::SetPositionMs(song, (double)((long long)pos));
            snd::Play(song, false, 0 == 1);
            Editor.SongStarted = true;
        }
    }
    // 効果音とカーソルは時計で進めるので、流している音源の位置と 20ms 以上離れたら音源に合わせ直す
    // (速度を変えた音源の長さの誤差や、処理が詰まって音源だけが進んだ時に、ずれが残らないように)
    if (const int song = EditorActiveSong(); song != -1 && Editor.SongStarted && snd::IsPlaying(song)) {
        const double offset = std::atof(tja::Document::GetValue(Editor.Doc.Header, "OFFSET").c_str()) * 1000.0;
        const double audioNow = snd::PositionMs(song) * Editor.PreviewSpeed + offset - Config.ChartOffset + Config.SongOffset;
        const double drift = audioNow - now;
        if (std::isfinite(drift) && std::abs(drift) > 20.0 && std::abs(drift) < 2000.0) {
            Editor.PreviewClock -= std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double, std::milli>(drift / Editor.PreviewSpeed));
        }
    }
    if(Editor.PreviewRollRevision!=Editor.Revision) {Editor.PreviewRollHits.clear();Editor.PreviewRollNext.clear();Editor.PreviewRollRevision=Editor.Revision;}
    const double volume=std::clamp(Config.SEVolume,0.0f,100.0f);
    auto& sounds=Skin.Base->Playing.SE;
    const auto play=[&](const SoundData& normal,bool emphasized=false){if(Editor.PreviewTaiko){
        const auto& big=&normal==&sounds.Don?sounds.DonBig:sounds.KaBig;
        const bool dedicated=emphasized&&big.Handle!=-1;
        const auto& sound=dedicated?big:normal;
        sound.SetVolume(numeric::Cast<float>(volume));sound.Play();
        if(emphasized&&!dedicated) {
            const int layer=snd::Duplicate(sound.Handle);
            if(layer!=-1) {
                snd::SetVolume(layer, numeric::Cast<int>(volume*2.55));
                snd::SetDeleteOnFinish(layer, true);
                snd::Play(layer, true);
            }
        }
    }};
    const auto firstNote=std::upper_bound(tl.Notes.begin(),tl.Notes.end(),Editor.PreviewLast,[](double t,const auto& n){return t<n.Time;});
    for(auto it=firstNote;it!=tl.Notes.end()&&it->Time<=now;++it) {
        if(it->Type=='1'||it->Type=='3')play(sounds.Don,it->Type=='3');
        if(it->Type=='2'||it->Type=='4')play(sounds.Ka,it->Type=='4');
    }
    const double rate=std::isfinite(Config.RollSpeed)?std::clamp(Config.RollSpeed,1.0,1000.0):30.0;
    const double interval=1000.0*Editor.PreviewSpeed/rate;
    for(size_t i=0;i<tl.Notes.size();++i) {
        const auto& note=tl.Notes[i];
        if(note.Type!='5'&&note.Type!='6'&&note.Type!='7'&&note.Type!='9')continue;
        if(note.End<=Editor.PreviewFrom||note.Time>now||note.End<=note.Time)continue;
        auto [nextIt,inserted]=Editor.PreviewRollNext.try_emplace(i,std::max(note.Time,Editor.PreviewLast));
        auto& next=nextIt->second;auto& hits=Editor.PreviewRollHits[i];
        const bool balloon=note.Type=='7'||note.Type=='9';
        previewroll::Advance(next,hits,note.Hits,balloon,now,note.End,interval,[&]{play(sounds.Don);},[&]{play(sounds.Balloon);});
    }
    Editor.PreviewLast = now;
    int m = 0;
    double pos = 0;
    if (tl.PosAt(now, m, pos)) {
        if (EditorMeasureRow(m) < 0) { Editor.Top = std::clamp(m, 0, std::max(EditorMeasureCount() - 1, 0)); EditorNormalizeFolds(); }
        const float width=EditorStandardMeasureWidth();
        const float x=(float)(width*std::clamp(EditorMeasureRatio(m),.05,16.0)*pos);
        if(x<EditorHorizontalOffset || x>=EditorHorizontalOffset+width) {
            EditorHorizontalOffset=editlayout::PageOffset(x,width,EditorMeasureRatio(m));
        }
    }
    else if (!tl.Measures.empty() && now > tl.Measures.back().Map.back().second + 1000.0) {
        EditorStopPreview();    // 最後まで流した
    }
}
