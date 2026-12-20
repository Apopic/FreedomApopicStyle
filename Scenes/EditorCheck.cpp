// 譜面制作: 譜面チェックの一覧
#include "../Game.hpp"

// ---- 譜面チェック ----
void Game::EditorRunCheck() {
    if (!Editor.Open) { return; }
    EditorStopPreview();
    const fs::path folder = Editor.Path.parent_path();
    Editor.CheckIssues = chartcheck::Check(Editor.Doc, [&](const std::string& file) {
        std::error_code ec;
        return fs::is_regular_file((folder / U8ToPath(file)).lexically_normal(), ec);
    });
    Editor.CheckTop = std::clamp(Editor.CheckTop, 0, std::max(0, (int)Editor.CheckIssues.size() - EditorCheckRows()));
    if (Editor.CheckSelected >= (int)Editor.CheckIssues.size()) { Editor.CheckSelected = -1; }
    Editor.Panel = EditorState::PanelType::Check;
}

int Game::EditorCheckRows() const {
    const UIRect p = EditorPanelRect();
    return std::max(1, (int)((p.B - p.T - EditorLine() * 4.2f) / (EditorLine() * 1.9f)));
}

auto Game::EditorCheckRow(int row) const -> UIRect {
    const UIRect p = EditorPanelRect();
    const float h = EditorLine() * 1.9f, top = p.T + EditorLine() * 2.2f + h * row;
    return { p.L + 16, top, p.R - 16, top + h - 4 };
}

// 指摘の場所へ移動する (ヘッダーの指摘はヘッダーのパネルを開く)
void Game::EditorCheckJump(int index) {
    const auto issue = Editor.CheckIssues[(size_t)index];
    Editor.CheckSelected = index;
    Editor.Panel = EditorState::PanelType::None;
    if (issue.Course >= 0 && issue.Course < (int)Editor.Doc.Courses.size() && issue.Course != Editor.Course) {
        EditorStoreFolds();
        Editor.Course = issue.Course;
        EditorLoadFolds();
    }
    if (issue.Measure < 0) { EditorClamp(); Editor.Panel = EditorState::PanelType::Header; }
    else {
        Editor.Selecting = false;
        Editor.CursorMeasure = std::min(issue.Measure, std::max(EditorMeasureCount() - 1, 0));
        Editor.CursorSlot = (int)(issue.Num * EditorDivOf(Editor.CursorMeasure) / std::max<int64_t>(issue.Den, 1));
        EditorClamp();
    }
    EditorMessage(issue.Text);
}

void Game::EditorCheckProc(const PointerState& pt) {
    const int n = (int)Editor.CheckIssues.size(), rows = EditorCheckRows();
    Editor.CheckTop = std::clamp(Editor.CheckTop - pt.Wheel * 2, 0, std::max(0, n - rows));
    for (int r = 0; r < rows && Editor.CheckTop + r < n; ++r) {
        if (pt.LeftPressed && EditorCheckRow(r).Contains(pt.X, pt.Y)) { EditorCheckJump(Editor.CheckTop + r); return; }
    }
}

void Game::EditorCheckDraw(const FontData& sfont) {
    const unsigned int white = gfx::Rgb(255, 255, 255), gray = gfx::Rgb(150, 150, 150);
    const UIRect p = EditorPanelRect();
    const float lh = EditorLine();
    const auto sum = chartcheck::Count(Editor.CheckIssues);
    const int n = (int)Editor.CheckIssues.size(), rows = EditorCheckRows();
    if (n == 0) {
        UIText(sfont, p.L + 16, p.T + lh, "譜面チェック", white);
        UIText(EditorPanelFont(), (p.L + p.R) * 0.5f, (p.T + p.B) * 0.5f, "問題は見つかりませんでした", white, 1);
        return;
    }
    UIText(sfont, p.L + 16, p.T + lh, FitText("譜面チェック: エラー " + std::to_string(sum.Errors) + " / 警告 " + std::to_string(sum.Warnings) + " / 参考 " + std::to_string(sum.Infos)
        + "   (クリックでその場所へ移動)", sfont.Handle, p.R - p.L - 32, false), white);
    for (int r = 0; r < rows && Editor.CheckTop + r < n; ++r) {
        const int index = Editor.CheckTop + r;
        const auto& issue = Editor.CheckIssues[(size_t)index];
        const UIRect row = EditorCheckRow(r);
        const bool over = row.Contains(PointerPrev.X, PointerPrev.Y);
        UIBox(row, over ? gfx::Rgb(80, 86, 110) : index == Editor.CheckSelected ? gfx::Rgb(60, 66, 92) : gfx::Rgb(44, 48, 64), 230);
        const bool error = issue.Severity == chartcheck::Level::Error, warning = issue.Severity == chartcheck::Level::Warning;
        const float cy = (row.T + row.B) * 0.5f, tag = EditorTextWidth("エラー") + 16.0f;
        UIBox({ row.L, row.T, row.L + tag, row.B }, error ? gfx::Rgb(176, 48, 56) : warning ? gfx::Rgb(176, 112, 24) : gfx::Rgb(64, 92, 140), 255);
        UIText(sfont, row.L + tag * 0.5f, cy, error ? "エラー" : warning ? "警告" : "参考", white, 1);
        std::string where = issue.Course < 0 ? std::string("全体") : Editor.Doc.CourseName((size_t)issue.Course);
        if (issue.Measure >= 0) { where += " " + std::to_string(issue.Measure + 1) + " 小節目"; }
        const float wherew = EditorTextWidth("Normal 0000 小節目") + 12.0f;
        UIText(sfont, row.L + tag + 10, cy, FitText(where, sfont.Handle, wherew - 6, false), gray);
        const float x = row.L + tag + 10 + wherew;
        UIText(sfont, x, cy, FitText(issue.Text, sfont.Handle, row.R - x - 10, false), white);
    }
    UIText(sfont, p.L + 16, p.B - lh, "[次郎] は太鼓さん次郎で遊ぶ時だけの指摘", gray);
    UIText(sfont, p.R - 16, p.B - lh, std::to_string(Editor.CheckTop + 1) + "-" + std::to_string(std::min(n, Editor.CheckTop + rows)) + " / " + std::to_string(n), gray, 2);
}
