// 譜面制作: グリッドの分割・範囲選択・コピーと貼り付け・元に戻す
#include "../Game.hpp"

std::vector<int> Game::EditorGridChoices() const {
    std::vector<int> grids(std::begin(EditorDivisions), std::end(EditorDivisions));
    for (const auto& list : { Config.EditorCustomGrids, Config.EditorGrids }) {
        for (int value : list) { if (value >= 1 && value <= EditorMaxDivision) { grids.push_back(value); } }
    }
    std::ranges::sort(grids); grids.erase(std::unique(grids.begin(), grids.end()), grids.end());
    return grids;
}

bool Game::EditorDefaultGrid(int division) {
    return std::ranges::find(EditorDivisions, division) != std::end(EditorDivisions);
}

int Game::EditorGridPageIndex() const {
    return std::clamp(Editor.GridPage, 0, std::max(0, ((int)EditorGridChoices().size() - 1) / EditorGridsPerPage));
}

std::vector<int> Game::EditorGridPanelChoices() const {
    auto choices = EditorGridChoices();
    const int start = EditorGridPageIndex() * EditorGridsPerPage;
    return { choices.begin() + start, choices.begin() + std::min(start + EditorGridsPerPage, (int)choices.size()) };
}

auto Game::EditorGridDeleteButton(int index) const -> UIRect {
    auto r = EditorPanelRow(index, 4);
    r.L = r.R - std::min(EditorLine() * 1.8f, (r.R - r.L) * 0.3f);
    return r;
}

void Game::EditorRemoveGrid(int division) {
    if (EditorDefaultGrid(division)) { EditorMessage("初期の分割数は削除できません"); return; }
    std::erase(Config.EditorCustomGrids, division);
    std::erase(Config.EditorGrids, division);
    if (Config.EditorGrids.empty()) { Config.EditorGrids = { 4, 8, 16 }; }
    if (Editor.Division == division) { EditorSelectDivision(16); }
    Config.Write(); EditorClamp();
    EditorMessage(std::to_string(division) + " 分割の登録を削除しました");
}

void Game::EditorAddGrid(int division) {
    if (division < 1 || division > EditorMaxDivision) { EditorMessage("分割数は 1～4096 の整数で指定してください"); return; }
    if (std::ranges::find(EditorDivisions, division) == std::end(EditorDivisions) &&
        std::ranges::find(Config.EditorCustomGrids, division) == Config.EditorCustomGrids.end()) {
        if (Config.EditorCustomGrids.size() >= 64) { EditorMessage("任意の分割数は 64 個まで登録できます"); return; }
        Config.EditorCustomGrids.push_back(division);
    }
    if (std::ranges::find(Config.EditorGrids, division) == Config.EditorGrids.end()) { Config.EditorGrids.push_back(division); }
    Config.Write(); EditorSelectDivision(division);
    EditorMessage(std::to_string(division) + " 分割を追加しました");
}

std::vector<int> Game::EditorGridList() const {
    std::vector<int> grids;
    for (int g : Config.EditorGrids) {
        if (g >= 1 && g <= EditorMaxDivision && std::ranges::find(grids, g) == grids.end()) { grids.push_back(g); }
    }
    std::ranges::sort(grids);
    if (grids.empty()) { grids = { 4, 8, 16 }; }
    return grids;
}

void Game::EditorSelectDivision(int division) {
    const int old = Editor.Division;
    Editor.Division = std::clamp(division, 1, EditorMaxDivision);
    Editor.CursorSlot = std::clamp((int)std::lround((double)Editor.CursorSlot * Editor.Division / old), 0, EditorDivOf(Editor.CursorMeasure) - 1);
}

void Game::EditorSetDivision(int dir) {
    const auto grids = EditorGridList();
    // 今の分割の次 / 前のよく使う分割 (今の分割が一覧に無くても、大きさの順で移動する)
    int next = Editor.Division;
    if (dir > 0) {
        auto it = std::ranges::upper_bound(grids, Editor.Division);
        next = it != grids.end() ? *it : grids.back();
    }
    else {
        auto it = std::ranges::lower_bound(grids, Editor.Division);
        next = it != grids.begin() ? *std::prev(it) : grids.front();
    }
    EditorSelectDivision(next);
}

auto Game::EditorCursorPos() const -> EditorPos { return { Editor.CursorMeasure, Editor.CursorSlot, EditorDivOf(Editor.CursorMeasure) }; }

int Game::EditorComparePos(const EditorPos& a, const EditorPos& b) {
    if (a.Measure != b.Measure) { return a.Measure < b.Measure ? -1 : 1; }
    return tja::ComparePos(a.Num, a.Den, b.Num, b.Den);
}

void Game::EditorBeginSelection() {
    if (!Editor.Selecting) {
        Editor.Selecting = true;
        Editor.SelMeasure = Editor.CursorMeasure;
        Editor.SelNum = Editor.CursorSlot;
        Editor.SelDen = EditorDivOf(Editor.CursorMeasure);
    }
}

auto Game::EditorSelection() const -> std::pair<EditorPos, EditorPos> {
    EditorPos a{ Editor.SelMeasure, Editor.SelNum, Editor.SelDen }, b = EditorCursorPos();
    if (EditorComparePos(a, b) > 0) { std::swap(a, b); }
    return { a, b };
}

bool Game::EditorInSelection(int measure, int64_t num, int64_t den) const {
    if (!Editor.Selecting) { return false; }
    const auto [a, b] = EditorSelection();
    const EditorPos p{ measure, num, den };
    return EditorComparePos(a, p) <= 0 && EditorComparePos(p, b) <= 0;
}

void Game::EditorRelative(const EditorPos& start, int measure, int64_t num, int64_t den, int64_t& outnum, int64_t& outden) {
    outden = std::lcm(den, start.Den);
    outnum = (int64_t)(measure - start.Measure) * outden + num * (outden / den) - start.Num * (outden / start.Den);
    tja::Reduce(outnum, outden);
}

bool Game::EditorCopy(bool cut) {
    auto* course = EditorCourse();
    if (course == nullptr || !Editor.Selecting) { EditorMessage("Shift+クリックか Shift+矢印で範囲を選んでください"); return false; }
    const auto [a, b] = EditorSelection();
    std::vector<EditorState::ClipItem> clip;
    for (int m = a.Measure; m <= b.Measure && m < (int)course->Measures.size(); ++m) {
        for (const auto& n : course->Measures[m].Notes) {
            if (!EditorInSelection(m, n.Num, n.Den)) { continue; }
            EditorState::ClipItem item;
            EditorRelative(a, m, n.Num, n.Den, item.Num, item.Den);
            item.Type = n.Type;
            clip.push_back(item);
        }
        for (const auto& c : course->Measures[m].Commands) {
            if (!EditorInSelection(m, c.Num, c.Den)) { continue; }
            EditorState::ClipItem item;
            EditorRelative(a, m, c.Num, c.Den, item.Num, item.Den);
            item.Command = c.Text;
            clip.push_back(item);
        }
    }
    if (clip.empty()) { EditorMessage("選択範囲に音符・命令がありません"); return false; }
    Editor.Clipboard = std::move(clip);
    if (cut) {
        EditorChange();
        for (int m = a.Measure; m <= b.Measure && m < (int)course->Measures.size(); ++m) {
            auto& measure = course->Measures[m];
            std::erase_if(measure.Notes, [&](const tja::Note& n) { return EditorInSelection(m, n.Num, n.Den); });
            std::erase_if(measure.Commands, [&](const tja::Command& c) { return EditorInSelection(m, c.Num, c.Den); });
        }
    }
    EditorMessage(std::to_string(Editor.Clipboard.size()) + (cut ? " 個を切り取りました" : " 個をコピーしました"));
    return true;
}

void Game::EditorPaste() {
    auto* course = EditorCourse();
    if (course == nullptr || Editor.Clipboard.empty()) { EditorMessage("コピーした音符がありません"); return; }
    EditorChange();
    const EditorPos base = EditorCursorPos();
    for (const auto& item : Editor.Clipboard) {
        // 貼り付け先 = カーソル + 相対位置 (小節をまたぐ時は足りない小節を足す)
        int64_t den = std::lcm(item.Den, base.Den);
        int64_t num = item.Num * (den / item.Den) + base.Num * (den / base.Den);
        int measure = base.Measure + (int)(num / den);
        num %= den;
        while (measure >= (int)course->Measures.size()) { course->Measures.emplace_back(); }
        if (item.Command.empty()) { tja::Document::SetNote(course->Measures[measure], num, den, item.Type); }
        else { tja::Document::AddCommand(course->Measures[measure], num, den, item.Command); }
    }
    EditorMessage(std::to_string(Editor.Clipboard.size()) + " 個を貼り付けました");
}

void Game::EditorUndo(bool redo) {
    auto& from = redo ? Editor.Redo : Editor.Undo;
    auto& to = redo ? Editor.Undo : Editor.Redo;
    if (from.empty()) { EditorMessage(redo ? "やり直せる操作がありません" : "元に戻せる操作がありません"); return; }
    ++Editor.Revision;
    EditorStopPreview();
    to.push_back({ std::move(Editor.Doc), Editor.Folds, Editor.Course, Editor.OpenFolds });
    Editor.Doc = std::move(from.back().Doc);
    Editor.Folds = std::move(from.back().Folds);
    Editor.OpenFolds = std::move(from.back().OpenFolds);
    Editor.Course = from.back().Course;
    from.pop_back();
    Editor.Dirty = true;
    EditorClamp();
}

void Game::EditorClose() {
    EditorStoreFolds();
    if (Editor.Dirty && std::chrono::steady_clock::now() > Editor.ExitConfirmUntil) {
        Editor.ExitConfirmUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        EditorMessage("保存していない変更があります。もう一度押すと保存せずに閉じます");
        return;
    }
    if (Editor.Dirty) { EditorAutoSaveRemove(); }       // 保存しないことを選んだ
    EditorReleaseSong();
    Editor.Open = false;
    Editor.Dirty = false;
    Editor.BrowseList = autosave::List(EditorAutoSaveFolder());
    Editor.Panel = EditorState::PanelType::None;
    Editor.Undo.clear();
    Editor.Redo.clear();
    if(EditorReturnScene==Scene::SongSelect) NowScene=EditorReturnScene;
}
