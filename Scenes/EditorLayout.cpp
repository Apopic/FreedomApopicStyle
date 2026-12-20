// 譜面制作: 画面の配置 (文字・グリッド・折りたたみ・パネル・ボタンの位置)
#include "../Game.hpp"
#include "../Library/EditorLayout.hpp"

float Game::EditorResX() const { return (float)Skin.Info.Resolution.X; }

float Game::EditorResY() const { return (float)Skin.Info.Resolution.Y; }

const FontData& Game::EditorPanelFont() const {
    const int size = std::clamp((int)std::lround(EditorResY() / 30.0f), 16, 44);
    if (size != EditorPanelFontSize || EditorPanelFontData.Handle == -1) {
        EditorPanelFontData.Delete();
        EditorPanelFontSize = size;
        EditorPanelFontData.Size = (float)size;
        EditorPanelFontData.Handle = txt::OpenFont({ "", "", (float)size, 2, 1, 0 });
    }
    return EditorPanelFontData.Handle != -1 ? EditorPanelFontData : EditorFont();
}

const FontData& Game::EditorFont() const {
    const int size = std::clamp((int)std::lround(EditorResY() / 44.0f), 14, 30);
    if (size != EditorFontSize || EditorFontData.Handle == -1) {
        EditorFontData.Delete();
        EditorFontSize = size;
        EditorFontData.Size = (float)size;
        EditorFontData.Handle = txt::OpenFont({ "", "", (float)size, 2, 1, 0 });
    }
    return EditorFontData.Handle != -1 ? EditorFontData : ConfigSmallFont();
}

float Game::EditorTextWidth(const std::string& str) const {
    const auto& font = EditorFont();
    const float measured = font.Handle != -1 ? (float)GetStrlenCached(str, font.Handle) : 0.0f;
    // Android のフォント準備前・文字幅取得失敗でも UI を画面外へ押し出さない。
    float estimated = 0;
    for (unsigned char c : str) {
        if ((c & 0xc0) == 0x80) { continue; }
        estimated += font.Size * (c < 0x80 ? 0.6f : 1.0f);
    }
    return measured > 0 && measured <= std::max(estimated * 2, font.Size * 2) ? measured : estimated;
}

float Game::EditorLine() const { return EditorFont().Size * 1.4f; }

float Game::EditorLabelWidth() const { return EditorTextWidth("BPM 0000.00") + 20.0f; }

auto Game::EditorGridArea() const -> UIRect {
    const float lh = EditorLine();
    const float top = std::max(EditorButtonsBottom, lh * 2.8f) + lh * 0.6f;
    return { 16.0f, top, EditorResX() - 16.0f, EditorResY() - lh * 2.2f };
}

float Game::EditorRowHeight() const { const UIRect a = EditorGridArea(); return (a.B - a.T) / EditorRows; }

const std::pair<int, int>* Game::EditorFoldAt(int measure) const {
    for (const auto& f : Editor.Folds) { if (f.first <= measure && measure <= f.second) { return &f; } }
    return nullptr;
}

const std::pair<int, int>* Game::EditorOpenFoldAt(int measure) const {
    for (const auto& f : Editor.OpenFolds) { if (f.first <= measure && measure <= f.second) { return &f; } }
    return nullptr;
}

void Game::EditorToggleFold(int measure) {
    if (const auto* closed = EditorFoldAt(measure)) {
        const auto range = *closed;
        std::erase(Editor.Folds, range);
        Editor.OpenFolds.push_back(range);
    }
    else if (const auto* opened = EditorOpenFoldAt(measure)) {
        const auto range = *opened;
        std::erase(Editor.OpenFolds, range);
        Editor.Folds.push_back(range);
        Editor.CursorMeasure = range.first; Editor.CursorSlot = 0;
    }
    EditorNormalizeFolds();
}

void Game::EditorRemoveFoldRegistration(int measure) {
    const auto* registered = EditorFoldAt(measure);
    if (!registered) { registered = EditorOpenFoldAt(measure); }
    if (!registered) { EditorMessage("この小節に折りたたみ登録はありません"); return; }
    const auto range = *registered;
    EditorChange();
    std::erase(Editor.Folds, range);
    std::erase(Editor.OpenFolds, range);
    EditorNormalizeFolds(); EditorClamp();
    EditorMessage("折りたたみ登録を解除しました (小節の内容は残ります)");
}

auto Game::EditorFoldDeleteButton(int row) const -> UIRect {
    const auto lane = EditorLane(row);
    const float size = EditorLine();
    return { lane.L - size * 2 - 8, lane.T - size - 4, lane.L - size - 8, lane.T - 4 };
}

auto Game::EditorFoldButton(int row) const -> UIRect {
    const auto lane = EditorLane(row);
    const float size = EditorLine();
    return { lane.L - size - 4, lane.T - size - 4, lane.L - 4, lane.T - 4 };
}

int Game::EditorNextRowMeasure(int measure) const {
    const auto* f = EditorFoldAt(measure);
    return (f ? f->second : measure) + 1;
}

int Game::EditorRowMeasure(int row) const {
    int m = Editor.Top;
    for (int r = 0; r < row; ++r) { m = EditorNextRowMeasure(m); }
    return m < const_cast<Game*>(this)->EditorMeasureCount() ? m : -1;
}

int Game::EditorMeasureRow(int measure) const {
    int m = Editor.Top;
    for (int r = 0; r < EditorRows; ++r) {
        if (measure >= m && measure < EditorNextRowMeasure(m)) { return r; }
        m = EditorNextRowMeasure(m);
    }
    return -1;
}

void Game::EditorNormalizeFolds() {
    const int n = EditorMeasureCount();
    std::vector<std::pair<int, int>> out;
    auto folds = Editor.Folds;
    std::ranges::sort(folds);
    for (auto [a, b] : folds) {
        a = std::clamp(a, 0, std::max(n - 1, 0)); b = std::clamp(b, a, std::max(n - 1, 0));
        if (b <= a) { continue; }
        if (!out.empty() && a <= out.back().second) { out.back().second = std::max(out.back().second, b); continue; }
        out.push_back({ a, b });
    }
    Editor.Folds = std::move(out);
    for (auto& f : Editor.OpenFolds) {
        f.first = std::clamp(f.first, 0, std::max(n - 1, 0));
        f.second = std::clamp(f.second, f.first, std::max(n - 1, 0));
    }
    std::erase_if(Editor.OpenFolds, [&](const auto& f) {
        return f.second <= f.first || std::ranges::any_of(Editor.Folds, [&](const auto& c) { return f.first <= c.second && c.first <= f.second; });
    });
    std::ranges::sort(Editor.OpenFolds);
    Editor.OpenFolds.erase(std::unique(Editor.OpenFolds.begin(), Editor.OpenFolds.end()), Editor.OpenFolds.end());
    if (const auto* f = EditorFoldAt(Editor.Top)) { Editor.Top = f->first; }
}

void Game::EditorRemapFolds(int at, int removed, int added) {
    auto remap = [&](auto& ranges) {
    std::vector<std::pair<int, int>> folds;
    for (auto [a, b] : ranges) {
        if (removed > 0) {
            const int end = at + removed;
            if (a >= at && b < end) { continue; }
            a = a >= end ? a - removed : (a >= at ? at : a);
            b = b >= end ? b - removed : (b >= at ? at - 1 : b);
        }
        if (a >= at) { a += added; }
        if (b >= at) { b += added; }
        if (b > a) { folds.push_back({ a, b }); }
    }
    ranges = std::move(folds);
    };
    remap(Editor.Folds); remap(Editor.OpenFolds);
}

void Game::EditorScrollRows(int dir) {
    for (; dir > 0; --dir) { const int next = EditorNextRowMeasure(Editor.Top); if (next < EditorMeasureCount()) { Editor.Top = next; } }
    for (; dir < 0; ++dir) { if (Editor.Top <= 0) { break; } Editor.Top = Editor.Top - 1; if (const auto* f = EditorFoldAt(Editor.Top)) { Editor.Top = f->first; } }
}

void Game::EditorFold() {
    const auto* course = EditorCourse();
    if (course == nullptr) { return; }
    if (!Editor.Selecting && (EditorFoldAt(Editor.CursorMeasure) || EditorOpenFoldAt(Editor.CursorMeasure))) { EditorToggleFold(Editor.CursorMeasure); return; }
    if (Editor.Selecting) {
        const auto [a, b] = EditorSelection();
        if (b.Measure <= a.Measure) { EditorMessage("2 小節以上を選ぶと折りたためます"); return; }
        Editor.Folds.push_back({ a.Measure, b.Measure });
        Editor.Selecting = false;
        Editor.CursorMeasure = std::min(b.Measure + 1, EditorMeasureCount() - 1);
        EditorNormalizeFolds();
        EditorMessage(std::to_string(b.Measure - a.Measure + 1) + " 小節を折りたたみました (行をクリックで開く)");
        return;
    }
    int added = 0;
    const int n = (int)course->Measures.size();
    for (int m = 0; m < n;) {
        int e = m;
        while (e < n && course->Measures[e].Notes.empty() && !course->Measures[e].Commands.empty()) { ++e; }
        if (e - m >= 3 && !(m <= Editor.CursorMeasure && Editor.CursorMeasure < e)) { Editor.Folds.push_back({ m, e - 1 }); ++added; m = e; }
        else { m = std::max(e, m + 1); }
    }
    EditorNormalizeFolds();
    EditorMessage(added > 0 ? "ギミックの帯 (音符の無い命令だけの小節が 3 つ以上続く所) を " + std::to_string(added) + " か所折りたたみました" : std::string("折りたためる所がありません (範囲を選ぶと、その小節を折りたためます)"));
}

void Game::EditorReveal(int measure) {
    if (measure < Editor.Top) { Editor.Top = measure; }
    if (const auto* f = EditorFoldAt(Editor.Top)) { Editor.Top = f->first; }
    while (EditorMeasureRow(measure) < 0 && Editor.Top < measure) { EditorScrollRows(1); }
}

double Game::EditorMeasureRatio(int measure) const {
    const double r = const_cast<Game*>(this)->EditorTimingAt(measure).Measure.Value();
    return std::isfinite(r) && r > 0 ? r : 1.0;
}

int Game::EditorDivOf(int measure) const {
    return (int)std::lround(std::clamp(Editor.Division * EditorMeasureRatio(measure), 1.0, (double)Editor.Division * 16));
}

float Game::EditorStandardMeasureWidth() const {
    const auto area = EditorGridArea();
    const float available = std::max(1.0f, area.R - 10 - area.L - EditorLabelWidth());
    return available;
}

void Game::EditorScrollHorizontal(int dir) {
    double longest=1;
    for(int row=0;row<EditorRows;++row) {
        const int m=EditorRowMeasure(row);
        if(m>=0)longest=std::max(longest,std::clamp(EditorMeasureRatio(m),.05,16.0));
    }
    const float width=EditorStandardMeasureWidth();
    EditorHorizontalOffset=std::clamp(EditorHorizontalOffset+dir*width,0.0f,(float)(width*(std::ceil(longest)-1)));
}

void Game::EditorShowCursorPage() {
    if (EditorMeasureCount() <= 0) { return; }
    const float width = EditorStandardMeasureWidth();
    const double ratio = std::clamp(EditorMeasureRatio(Editor.CursorMeasure), 0.05, 16.0);
    const float x = (float)(width * ratio * Editor.CursorSlot / std::max(EditorDivOf(Editor.CursorMeasure), 1));
    // 前・次のページに出た時だけ切り替える (見えている間はそのまま)
    if (x < EditorHorizontalOffset || x >= EditorHorizontalOffset + width) {
        EditorHorizontalOffset = editlayout::PageOffset(x, width, ratio);
    }
}

auto Game::EditorLane(int row) const -> UIRect {
    const UIRect a = EditorGridArea();
    const float h = EditorRowHeight(), top = a.T + h * row;
    const float left = a.L + EditorLabelWidth() - EditorHorizontalOffset;
    const int measure = EditorRowMeasure(row);
    const float width = measure < 0 || EditorFoldAt(measure) ? std::max(1.0f, a.R - 10 - left)
        : EditorStandardMeasureWidth() * (float)std::clamp(EditorMeasureRatio(measure), 0.05, 16.0);
    return { left, top + h * 0.45f, left + width, top + h * 0.92f };
}

float Game::EditorX(const UIRect& lane, double pos) const { return lane.L + (lane.R - lane.L) * (float)pos; }

float Game::EditorNoteWidthPerHeight(char type) const {
    const auto& img = Skin.Base->Playing.Image.Note;
    const int index = EditorNoteImage(type);
    if (index < 0 || index >= (int)img.Handles.size() || img.Size.Height <= 0) {
        return type == '3' || type == '4' || type == '6' || type == '9' ? 0.84f : 0.6f;
    }
    const void* first = img.Handles.empty() ? nullptr : (const void*)img.Handles.front().Tex.get();
    if (EditorNoteBoundsPath != img.SourcePath || EditorNoteBoundsHandle != first) {
        EditorNoteBoundsPath = img.SourcePath; EditorNoteBoundsHandle = first;
        EditorNoteWidthFractions.assign(img.Handles.size(), 1.0f);
        // 画像の透明な余白を除き、実際に見える音符の幅を一度だけ調べる。
        int width = 0, height = 0;
        const std::vector<uint32_t> pixels = img.SourcePath.empty() ? std::vector<uint32_t>() : gfx::LoadPixels(img.SourcePath, width, height);
        if (!pixels.empty()) {
            const int columns = std::max(1, img.Div.X), rows = std::max(1, img.Div.Y);
            const int w = width / columns, h = height / rows;
            if (w > 0 && h > 0 && (int64_t)width * height <= 16000000) {
                for (int i = 0; i < (int)img.Handles.size() && i < columns * rows; ++i) {
                    float radius = 0;
                    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                        const int px = (i % columns) * w + x, py = (i / columns) * h + y;
                        if ((pixels[(size_t)py * width + px] >> 24) > 0) {
                            radius = std::max(radius, std::abs(x + 0.5f - w * 0.5f) + 0.5f);
                        }
                    }
                    if (radius > 0) { EditorNoteWidthFractions[i] = std::min(1.0f, 2 * radius / w); }
                }
            }
        }
    }
    const float fraction = index < (int)EditorNoteWidthFractions.size() ? EditorNoteWidthFractions[index] : 1.0f;
    return 1.2f * img.Size.Width / img.Size.Height * fraction;
}

float Game::EditorGridNoteHeight() const {
    // 4/4小節を16等分した1区間を基準に、通常音符の輪郭直径を61.731%へ揃える。
    // ユーザー指定により、従来の64.98%からさらに5%縮小。
    // 透明な画像余白を含むフレーム寸法、BPM、ハイスピードや密度には依存しない。
    constexpr float diameterRatio = 0.61731f;
    const float extent = std::max(EditorNoteWidthPerHeight('1'), EditorNoteWidthPerHeight('2'));
    return EditorStandardMeasureWidth() / 16.0f * diameterRatio / std::max(0.01f, extent);
}

auto Game::EditorPanelRect() const -> UIRect {
    return { EditorResX() * 0.06f, EditorResY() * 0.1f, EditorResX() * 0.94f, EditorResY() * 0.94f };
}

auto Game::EditorPanelRow(int i, int columns) const -> UIRect {
    const UIRect p = EditorPanelRect();
    // 行の高さは、今のパネルの項目がパネルに入るいちばん大きい高さ (編集画面の行の 3 倍まで)
    int total = 16;
    switch (Editor.Panel) {
    case EditorState::PanelType::Commands: total = (int)EditorCommandTemplates().size(); break;
    case EditorState::PanelType::Gimmick: total = (int)EditorGimmicks().size(); break;
    case EditorState::PanelType::Grid: total = (int)EditorGridPanelChoices().size() + 3; break;
    case EditorState::PanelType::Header: total = (int)EditorHeaderFields().size(); break;
    default: break;
    }
    const int rows = std::max(1, (total + columns - 1) / columns);
    // 分割数のパネルは下に説明が無いので、ボタンをパネルいっぱいまで大きくする
    const bool fill = Editor.Panel == EditorState::PanelType::Grid;
    const float avail = (p.B - p.T) - EditorLine() * 2.0f - EditorLine() * (fill ? 0.6f : 3.2f);
    const float lh = fill ? std::max(avail / rows, EditorLine() * 1.8f) : std::clamp(avail / rows, EditorLine() * 1.8f, EditorLine() * 3.4f);
    const float colw = (p.R - p.L - 32.0f) / columns;
    const int col = i % columns, row = i / columns;
    return { p.L + 16.0f + colw * col, p.T + EditorLine() * 2.0f + lh * row, p.L + 16.0f + colw * (col + 1) - 8.0f, p.T + EditorLine() * 2.0f + lh * row + lh - 6.0f };
}

auto Game::EditorCommandSections() -> const std::vector<EditorPanelSection>& {
    static const std::vector<EditorPanelSection> list = {
        { "テンポ・スクロール", { 0, 1, 3 } }, { "小節", { 2, 6, 7 } }, { "ゴーゴー", { 4, 5 } },
        { "分岐", { 8, 9, 10, 11, 12, 13, 14 } }, { "範囲選択", { 16, 17 } }, { "その他", { 15 } },
    };
    return list;
}

auto Game::EditorGimmickSections() -> const std::vector<EditorPanelSection>& {
    static const std::vector<EditorPanelSection> list = {
        { "速度・逆走", { 0, 1, 8, 16, 17 } }, { "停止", { 2, 3, 11, 12 } }, { "瞬間移動", { 4, 5, 6 } },
        { "出現・点滅", { 7, 9, 10, 18, 19 } }, { "背面・その他", { 13, 14, 15 } },
    };
    return list;
}

auto Game::EditorSectionLayout(const std::vector<EditorPanelSection>& sections, size_t count, int columns) const -> EditorPanelLayout {
    EditorPanelLayout out;
    out.Items.assign(count, UIRect{ -10000, -10000, -10000, -10000 });
    const UIRect p = EditorPanelRect();
    const float line = EditorLine(), headh = line * 1.3f;
    int rows = 0;
    for (const auto& sec : sections) { rows += std::max(1, ((int)sec.Items.size() + columns - 1) / columns); }
    const float avail = (p.B - p.T) - line * 2.0f - line * 3.2f - headh * sections.size();
    const float rowh = std::clamp(avail / std::max(rows, 1), line * 1.8f, line * 3.4f);
    const float colw = (p.R - p.L - 32.0f) / columns;
    float y = p.T + line * 1.9f;
    for (const auto& sec : sections) {
        out.Headers.push_back({ sec.Name, y + headh * 0.5f });
        y += headh;
        for (size_t k = 0; k < sec.Items.size(); ++k) {
            const int col = (int)k % columns, row = (int)k / columns;
            const float x = p.L + 16.0f + colw * col, top = y + rowh * row;
            if (sec.Items[k] >= 0 && sec.Items[k] < (int)count) { out.Items[sec.Items[k]] = { x, top, x + colw - 8.0f, top + rowh - 6.0f }; }
        }
        y += rowh * std::max(1, ((int)sec.Items.size() + columns - 1) / columns);
    }
    return out;
}

auto Game::EditorCommandLayout() const -> EditorPanelLayout { return EditorSectionLayout(EditorCommandSections(), EditorCommandTemplates().size(), 4); }

auto Game::EditorGimmickLayout() const -> EditorPanelLayout { return EditorSectionLayout(EditorGimmickSections(), EditorGimmicks().size(), 3); }

auto Game::EditorHeaderFields() -> const std::vector<EditorHeaderField>& {
    static const std::vector<EditorHeaderField> fields = {
        { "TITLE", false, "曲名" }, { "SUBTITLE", false, "サブタイトル" }, { "BPM", false, "最初の BPM" },
        { "WAVE", false, "音源ファイル (譜面からの相対パス)" }, { "SONGURL", false, "音源の URL" },
        { "BGMOVIE", false, "背景動画 (譜面からの相対パス)" }, { "MOVIEURL", false, "動画の URL" },
        { "MOVIEOFFSET", false, "動画の開始位置のずれ (秒。正で遅く)" },
        { "OFFSET", false, "音源の始まりと譜面のずれ (秒)" }, { "DEMOSTART", false, "選曲画面で流し始める位置 (秒)" },
        { "GENRE", false, "ジャンル" }, { "SONGVOL", false, "曲の音量" }, { "SEVOL", false, "効果音の音量" },
        { "COURSE", true, "コース (Easy / Normal / Hard / Oni / Edit)" }, { "LEVEL", true, "レベル" }, { "BALLOON", true, "風船の打数 (カンマ区切り)" },
        { "SCOREINIT", true, "初項" }, { "SCOREDIFF", true, "公差" },
    };
    return fields;
}

auto Game::EditorFieldsRect() const -> UIRect {
    const float height = std::min(EditorResY() * 0.9f, EditorLine() * (4.4f + 1.8f * Editor.FormFields.size()));
    return { EditorResX() * 0.08f, (EditorResY() - height) * 0.5f, EditorResX() * 0.92f, (EditorResY() + height) * 0.5f };
}

auto Game::EditorFieldRect(int index) const -> UIRect {
    const auto p = EditorFieldsRect();
    const float row = (p.B - p.T - EditorLine() * 4) / std::max<size_t>(1, Editor.FormFields.size());
    const float top = p.T + EditorLine() * 1.8f + index * row;
    return { p.L + (p.R - p.L) * 0.35f, top, p.R - 16, top + row - 4 };
}

auto Game::EditorFieldsButton(int index) const -> UIRect {
    const auto p = EditorFieldsRect();
    const float width = (p.R - p.L - 48) * 0.5f;
    return { p.L + 16 + index * (width + 16), p.B - EditorLine() * 1.8f, p.L + 16 + index * (width + 16) + width, p.B - 8 };
}

auto Game::EditorEditRect() const -> UIRect {
    const float lh = EditorLine();
    return { EditorResX() * 0.1f, EditorResY() * 0.3f, EditorResX() * 0.9f, EditorResY() * 0.3f + lh * 6.6f };
}

auto Game::EditorEditBox() const -> UIRect {
    const UIRect p = EditorEditRect();
    const float lh = EditorLine();
    return { p.L + 20, p.T + lh * 1.8f, p.R - 20, p.T + lh * 3.6f };
}

auto Game::EditorEditButton(int i) const -> UIRect {
    const UIRect p = EditorEditRect();
    const float lh = EditorLine(), w = (p.R - p.L - 60.0f) / 2.0f, h = lh * 1.9f;
    const float x = p.L + 20.0f + (w + 20.0f) * i;
    return { x, p.B - h - 16.0f, x + w, p.B - 16.0f };
}

auto Game::EditorStartButton(int i) const -> UIRect {
    const float w = std::min(EditorResX() * 0.5f, EditorResX() - 64.0f), h = EditorLine() * 2.8f;
    const float cx = EditorResX() * 0.5f, y = EditorResY() * 0.34f + (h + 18.0f) * i;
    return { cx - w * 0.5f, y, cx + w * 0.5f, y + h };
}

auto Game::EditorHeaderVisibilityButton(int row) const -> UIRect {
    const UIRect r = EditorPanelRow(row, 2);
    const float side = std::min(r.B - r.T - 8.0f, EditorPanelFont().Size * 1.35f);
    const float cy = (r.T + r.B) * 0.5f;
    return { r.R - 6.0f - side, cy - side * 0.5f, r.R - 6.0f, cy + side * 0.5f };
}

void Game::EditorToggleHeaderVisibility(const char* key) {
    if (!Editor.Open || (std::string_view(key) != "TITLE" && std::string_view(key) != "SUBTITLE")) { return; }
    std::string value = tja::Document::GetValue(Editor.Doc.Header, key);
    const bool hidden = value.starts_with("--");
    if (hidden) { value.erase(0, 2); }
    else { value.insert(0, "--"); }
    EditorChange();
    tja::Document::SetValue(Editor.Doc.Header, key, value);
    EditorMessage(std::string(key) + (hidden ? ": 演奏画面に表示" : ": 演奏画面では非表示"));
}

auto Game::EditorWaveButton(int row) const -> UIRect {
    const UIRect r = EditorPanelRow(row, 2);
    return { r.R - EditorTextWidth("参照…") - 24.0f, r.T + 2, r.R - 4, r.B - 2 };
}

auto Game::EditorHeaderButton(int i) const -> UIRect {
    const UIRect p = EditorPanelRect();
    const float w = (p.R - p.L - 48.0f) / 2.0f, h = EditorLine() * 1.9f;
    const float x = p.L + 16.0f + (w + 16.0f) * i;
    return { x, p.B - h - 12.0f, x + w, p.B - 12.0f };
}
