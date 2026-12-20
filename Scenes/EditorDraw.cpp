// 譜面制作: 描画
#include "../Game.hpp"

void Game::EditorDraw() {
    const FontData& font = ConfigFont();
    const FontData& sfont = EditorFont();
    const unsigned int white = gfx::Rgb(255, 255, 255), black = gfx::Rgb(0, 0, 0), gray = gfx::Rgb(150, 150, 150), accent = gfx::Rgb(255, 200, 40);
    const float resx = EditorResX(), resy = EditorResY(), lh = EditorLine();
    gfx::Box((float)(0), (float)(0), (float)((int)resx), (float)((int)resy), gfx::Rgb(22, 24, 34), true);

    if (!Editor.Open && Editor.Browsing) {
        EditorBrowseDraw(sfont);
    }
    else if (!Editor.Open) {
        UIText(font, resx * 0.5f, resy * 0.25f, "譜面制作", white, 1);
        std::vector<std::string> labels = { "新しい譜面を作る…", "譜面を開く…", "戻る" };
        if (!Editor.BrowseList.empty()) { labels.insert(labels.begin() + 2, "自動保存から復元… (" + std::to_string(Editor.BrowseList.size()) + " 件)"); }
        for (int i = 0; i < (int)labels.size(); ++i) {
            const UIRect b = EditorStartButton(i);
            UIBox(b, gfx::Rgb(50, 54, 70), 230);
            UIBox(b, white, 160, false);
            UIText(EditorPanelFont(), (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, labels[i], white, 1);
        }
        UIText(sfont, resx * 0.5f, resy * 0.85f, FitText("選曲画面で F7 を押すと、選んでいる譜面を編集できます", sfont.Handle, resx - 32, false), gray, 1);
    }
    else {
        // ボタン
        const auto buttons = EditorButtons();
        for (const auto& g : EditorGroups) {
            UIBox(g.Rect, gfx::Rgb(34, 37, 50), 255);
            UIBox(g.Rect, gfx::Rgb(80, 86, 110), 255, false);
            UIText(sfont, g.Rect.L + 10.0f, (g.Rect.T + g.Rect.B) * 0.5f, g.Label, gfx::Rgb(170, 175, 195));
        }
        const EditorButton* hovered = nullptr;
        for (const auto& b : buttons) {
            const bool over = b.Rect.Contains(PointerPrev.X, PointerPrev.Y) && Editor.Panel == EditorState::PanelType::None;
            if (over) { hovered = &b; }
            UIBox(b.Rect, b.Active ? gfx::Rgb(214, 116, 20) : over ? gfx::Rgb(72, 78, 100) : gfx::Rgb(50, 54, 70), 230);
            UIBox(b.Rect, white, over ? 200 : 120, false);
            if (b.Icon == EditorIcon::None) {
                UIText(sfont, (b.Rect.L + b.Rect.R) * 0.5f, (b.Rect.T + b.Rect.B) * 0.5f, b.Label, white, 1);
            }
            else { EditorDrawIcon(b, white); }
        }
        EditorDrawGrid(sfont);
        // ボタンにカーソルを合わせると名前と下部の概要を表示する。
        if (hovered != nullptr) {
            const float w = EditorTextWidth(hovered->Label) + 16.0f, th = sfont.Size + 10.0f;
            const float x = std::min(hovered->Rect.L, resx - w - 8.0f), y = hovered->Rect.B + 4.0f;
            UIBox({ x, y, x + w, y + th }, gfx::Rgb(44, 48, 66), 255);
            UIText(sfont, x + 8.0f, y + th * 0.5f, hovered->Label, white);
        }
    }

    // 下部: ファイル名・お知らせ・操作方法
    std::string bottom;
    std::string hoverhelp;
    if (Editor.Open && Editor.Panel == EditorState::PanelType::None) {
        for (const auto& b : EditorButtons()) {
            if (b.Rect.Contains(PointerPrev.X, PointerPrev.Y)) { hoverhelp = EditorButtonHelp(b.Label); break; }
        }
        if (hoverhelp.empty()) {
            for (int row = 0; row < EditorRows; ++row) {
                const int m = EditorRowMeasure(row);
                if (m < 0) { break; }
                const auto* registered = EditorFoldAt(m) ? EditorFoldAt(m) : EditorOpenFoldAt(m);
                if (registered && registered->first == m && EditorFoldDeleteButton(row).Contains(PointerPrev.X, PointerPrev.Y)) {
                    hoverhelp = "×: 折りたたみ登録を解除する。小節・音符・命令は残る (Ctrl+Z で戻せる)"; break;
                }
            }
        }
    }
    if (!hoverhelp.empty()) { bottom = hoverhelp; }
    else if (std::chrono::steady_clock::now() < Editor.MessageUntil) { bottom = Editor.Message; }
    else if (Editor.Open) {
#ifndef __ANDROID__
        bottom = PathToU8(Editor.Path.filename()) + (Editor.Dirty ? " *" : "") + "   左クリック: 置く  右クリック: 消す  Shift+クリック: 範囲選択  Ctrl+C/X/V: コピー/切り取り/貼り付け  0-9: 種類  Space: 再生/停止  Ctrl+S: 保存  Ctrl+Z: 元に戻す  F5: テストプレイ  Esc: 閉じる";
#else
        bottom = PathToU8(Editor.Path.filename()) + (Editor.Dirty ? " *" : "") + "   太鼓のカッ (左右): カーソルを前・後ろへ  右のドン: 置いて次へ  左のドン: 消す  上下にドラッグ: 小節のスクロール  上のボタン: 保存・再生・範囲選択・コピーなど";
#endif
    }
    {
        const auto lines = WrapText(bottom, sfont.Handle, resx - 32);
        const size_t n = std::min<size_t>(lines.size(), 2);
        for (size_t i = 0; i < n; ++i) {
            UIText(sfont, 16, resy - lh * (0.75f + (float)(n - 1 - i)), FitText(lines[i], sfont.Handle, resx - 32, false),
                std::chrono::steady_clock::now() < Editor.MessageUntil ? accent : gray);
        }
    }

    // パネル
    if (Editor.Open && Editor.Panel != EditorState::PanelType::None) {
        const UIRect p = EditorPanelRect();
        UIBox({ 0, 0, resx, resy }, black, 110);
        UIBox(p, gfx::Rgb(18, 20, 32), 240);
        UIBox(p, white, 200, false);
        if (Editor.Panel == EditorState::PanelType::Check) { EditorCheckDraw(sfont); }
        else if (Editor.Panel == EditorState::PanelType::Commands) {
            const std::string where = Editor.Selecting
                ? std::string("範囲を選択中: 範囲の始まりに入れ、#GOGOSTART・#BARLINEOFF・#SCROLL・#BPMCHANGE は範囲の終わりで元に戻す。グラデーションは「#SCROLL 1>3」(音符ごと)・「#SCROLL 1>3 小節」(小節線ごと)")
                : "命令を挿入 (カーソルの位置: " + std::to_string(Editor.CursorMeasure + 1) + " 小節目 " + std::to_string(Editor.CursorSlot) + "/" + std::to_string(EditorDivOf(Editor.CursorMeasure)) + ")  /  譜面の命令は クリック: 編集  右クリック: 削除";
            UIText(sfont, p.L + 16, p.T + lh, FitText(where, sfont.Handle, p.R - p.L - 32, false), white);
            const auto& list = EditorCommandTemplates();
            const auto layout = EditorCommandLayout();
            for (const auto& [name, hy] : layout.Headers) { UIText(sfont, p.L + 18, hy, name, accent); }
            for (int i = 0; i < (int)list.size(); ++i) {
                const UIRect r = layout.Items[i];
                UIBox(r, gfx::Rgb(50, 54, 70), 230);
                UIText(EditorPanelFont(), (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f, FitText(list[i].first, EditorPanelFont().Handle, r.R - r.L - 8, false), white, 1);
            }
        }
        else if (Editor.Panel == EditorState::PanelType::Estimate) {
            const auto& r = Editor.Estimate;
            const double bpm = r.Bpm;
            const std::string lines[] = {
                "音源から推定した値 (目安)",
                "BPM: " + FormatNumber(bpm, std::abs(bpm - std::round(bpm)) < 1e-6 ? 0 : 2) + "   (今: " + tja::Document::GetValue(Editor.Doc.Header, "BPM") + ")",
                "OFFSET: " + FormatNumber(-r.FirstDownbeat, 3) + " 秒   (最初の小節の頭 = 音源の " + FormatNumber(r.FirstDownbeat, 3) + " 秒。今: " + tja::Document::GetValue(Editor.Doc.Header, "OFFSET") + ")",
                "拍子: " + std::to_string(r.BeatsPerMeasure) + "/4" + (r.BeatsPerMeasure != 4 ? "   (各コースの最初の小節に #MEASURE を入れます)" : ""),
                "確からしさ: " + FormatNumber(r.Confidence * 100.0, 0) + "%   (低い時は BPM が半分・倍などになっていることがあります)",
                "音源長: " + FormatNumber(r.DurationSeconds, 2) + " 秒 / 概算 " + std::to_string(tempo::MeasureCount(r.DurationSeconds, r.Bpm, -r.FirstDownbeat, r.BeatsPerMeasure)) + " 小節 (小節数の適用は「音源長→小節数」)",
            };
            float y = p.T + lh;
            for (const auto& line : lines) {
                UIText(sfont, p.L + 16, y, FitText(line, sfont.Handle, p.R - p.L - 32, false), white);
                y += lh * 1.4f;
            }
            const char* labels[] = { "適用 (Enter)", "キャンセル (Esc)" };
            for (int i = 0; i < 2; ++i) {
                const UIRect b = EditorHeaderButton(i);
                UIBox(b, i == 0 ? gfx::Rgb(214, 116, 20) : gfx::Rgb(60, 64, 84), 230);
                UIText(sfont, (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, labels[i], white, 1);
            }
        }
        else if (Editor.Panel == EditorState::PanelType::Gimmick) {
            const EditorTiming t = EditorTimingAt(Editor.CursorMeasure);
            UIText(sfont, p.L + 16, p.T + lh, FitText("ギミックを挿入 (" + std::to_string(Editor.CursorMeasure + 1) + " 小節目の前 / BPM " + EditorNum(t.Bpm)
                + " / 拍子 " + EditorFracText(t.Measure.Num, t.Measure.Den) + ")  クリックで数値を入れて挿入", sfont.Handle, p.R - p.L - 32, false), white);
            const auto& list = EditorGimmicks();
            int hover = -1;
            const auto layout = EditorGimmickLayout();
            for (const auto& [name, hy] : layout.Headers) { UIText(sfont, p.L + 18, hy, name, accent); }
            for (int i = 0; i < (int)list.size(); ++i) {
                const UIRect r = layout.Items[i];
                const bool over = r.Contains(PointerPrev.X, PointerPrev.Y);
                if (over) { hover = i; }
                UIBox(r, over ? gfx::Rgb(80, 86, 110) : gfx::Rgb(50, 54, 70), 230);
                UIText(EditorPanelFont(), (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f, FitText(list[i].Name, EditorPanelFont().Handle, r.R - r.L - 8, false), white, 1);
            }
            const std::string help = hover >= 0 ? std::string(list[hover].Help) : std::string("次郎形式再生ボタンで、次郎形式の時刻・疑似再生に切り替えられます");
            UIText(sfont, p.L + 16, p.B - lh * 1.2f, FitText(help, sfont.Handle, p.R - p.L - 32, false), gray);
        }
        else if (Editor.Panel == EditorState::PanelType::Grid) {
            UIText(sfont, p.L + 16, p.T + lh, FitText("分割数: クリックで選択 / 右クリックで★切替 / ×で登録削除 (初期の分割数は削除不可)", sfont.Handle, p.R - p.L - 32, false), white);
            const auto favorites = EditorGridList();
            const auto grids = EditorGridPanelChoices();
            for (int i = 0; i < (int)grids.size() + 3; ++i) {
                const UIRect r = EditorPanelRow(i, 4);
                if (i > (int)grids.size()) {
                    const bool previous = i == (int)grids.size() + 1;
                    const int page = EditorGridPageIndex(), last = ((int)EditorGridChoices().size() - 1) / EditorGridsPerPage;
                    UIBox(r, gfx::Rgb(50, 54, 70), 230);
                    UIText(sfont, (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f,
                        previous ? "◀ 前へ" : "次へ ▶  " + std::to_string(page + 1) + "/" + std::to_string(last + 1),
                        previous ? (page > 0 ? white : gray) : (page < last ? white : gray), 1);
                    continue;
                }
                if (i == (int)grids.size()) {
                    UIBox(r, gfx::Rgb(60, 90, 110), 230);
                    UIText(EditorPanelFont(), (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f, "+ 任意の分割数", white, 1); continue;
                }
                const int g = grids[i];
                const bool fav = std::ranges::find(favorites, g) != favorites.end();
                const bool current = g == Editor.Division;
                UIBox(r, current ? gfx::Rgb(214, 116, 20) : gfx::Rgb(50, 54, 70), 230);
                const auto remove = EditorGridDeleteButton(i);
                const float right = EditorDefaultGrid(g) ? r.R : remove.L;
                UIText(EditorPanelFont(), (r.L + right) * 0.5f, (r.T + r.B) * 0.5f, FitText((fav ? "★ " : "") + std::to_string(g) + " 分割", EditorPanelFont().Handle, right - r.L - 8, false), white, 1);
                if (!EditorDefaultGrid(g)) {
                    UIBox(remove, gfx::Rgb(116, 48, 60), 255);
                    UIText(sfont, (remove.L + remove.R) * 0.5f, (remove.T + remove.B) * 0.5f, "×", white, 1);
                }
            }
        }
        else {
            UIText(sfont, p.L + 16, p.T + lh, FitText("ヘッダー (クリックで編集 / 目: 演奏画面の表示切替 / コース項目は今のコースだけ)", sfont.Handle, p.R - p.L - 32, false), white);
            const auto& fields = EditorHeaderFields();
            // 値の欄は、いちばん長い項目名のすぐ右から (説明が省略されにくいよう、名前の欄を必要な幅だけにする)
            float keyw = 0;
            for (const auto& f : fields) { keyw = std::max(keyw, (float)GetStrlenCached(f.Key, EditorPanelFont().Handle)); }
            for (int i = 0; i < (int)fields.size(); ++i) {
                const UIRect r = EditorPanelRow(i, 2);
                const auto& f = fields[i];
                std::string value = tja::Document::GetValue(f.CourseField ? EditorCourse()->Header : Editor.Doc.Header, f.Key);
                if (value.empty() && (std::string_view(f.Key) == "SONGVOL" || std::string_view(f.Key) == "SEVOL")) { value = "100"; }
                UIBox(r, gfx::Rgb(36, 40, 54), 230);
                const bool button = std::string(f.Key) == "WAVE" || std::string(f.Key) == "BGMOVIE" || std::string(f.Key) == "SONGURL" || std::string(f.Key) == "MOVIEURL";
                const bool visibility = std::string_view(f.Key) == "TITLE" || std::string_view(f.Key) == "SUBTITLE";
                const float vr = visibility ? EditorHeaderVisibilityButton(i).L - 8.0f : button ? r.R - EditorTextWidth("参照…") - 28.0f : r.R - 8.0f;
                const float labelWidth = std::min(keyw, std::max(1.0f, (vr - r.L - 28.0f) * 0.5f));
                UIText(EditorPanelFont(), r.L + 8, (r.T + r.B) * 0.5f,
                    FitText(f.Key, EditorPanelFont().Handle, labelWidth, false), f.CourseField ? gfx::Rgb(160, 210, 255) : white);
                const float vx = r.L + 8.0f + labelWidth + 20.0f;
                UIText(EditorPanelFont(), vx, (r.T + r.B) * 0.5f, FitText(value.empty() ? std::string(f.Help) : value, EditorPanelFont().Handle, std::max(1.0f, vr - vx), false), value.empty() ? gray : white);
                if (button) {
                    const UIRect b = EditorWaveButton(i);
                    UIBox(b, gfx::Rgb(60, 64, 84), 230);
                    UIText(sfont, (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, std::string(f.Key) == "WAVE" || std::string(f.Key) == "BGMOVIE" ? "参照…" : "取得", white, 1);
                }
                if (visibility) {
                    const bool hidden = value.starts_with("--");
                    EditorButton icon;
                    icon.Rect = EditorHeaderVisibilityButton(i);
                    icon.Icon = hidden ? EditorIcon::Hidden : EditorIcon::Visible;
                    UIBox(icon.Rect, hidden ? gfx::Rgb(78, 104, 150) : gfx::Rgb(60, 64, 84), 255);
                    EditorDrawIcon(icon, white);
                }
            }
            const char* labels[] = { "コースを追加", "このコースを削除" };
            for (int i = 0; i < 2; ++i) {
                const UIRect b = EditorHeaderButton(i);
                UIBox(b, gfx::Rgb(60, 64, 84), 230);
                UIText(sfont, (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, labels[i], white, 1);
            }
        }
    }
    if (Editor.Open && Editor.Recover) { EditorRecoverDraw(sfont); }
#ifndef __ANDROID__
    EditorDrawFields();
    if (Editor.Editing) {
        const UIRect p = EditorEditRect(), box = EditorEditBox();
        UIBox({ 0, 0, resx, resy }, black, 120);
        UIBox(p, gfx::Rgb(18, 20, 32), 245);
        UIBox(p, accent, 255, false);
        UIText(sfont, p.L + 20, p.T + lh * 0.9f, FitText(Editor.EditLabel, sfont.Handle, p.R - p.L - 40, false), white);
        UIBox(box, gfx::Rgb(36, 40, 54), 255);
        UIBox(box, gray, 255, false);
        gfx::SetClip((int)box.L + 8, (int)box.T, (int)box.R - 8, (int)box.B);
        EditorDrawKeyInput((int)box.L + 12, (int)((box.T + box.B) * 0.5f - sfont.Size * 0.5f), Editor.EditHandle);
        gfx::ResetClip();
        const char* labels[] = { "決定 (Enter)", "キャンセル (Esc)" };
        for (int i = 0; i < 2; ++i) {
            const UIRect b = EditorEditButton(i);
            const bool over = b.Contains(PointerPrev.X, PointerPrev.Y);
            UIBox(b, i == 0 ? (over ? gfx::Rgb(255, 220, 90) : accent) : (over ? gfx::Rgb(80, 86, 110) : gfx::Rgb(60, 64, 84)), 240);
            UIText(sfont, (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, labels[i], white, 1);
        }
    }
    if (Editor.Picker) {
        UIBox({ 0, 0, resx, resy }, black, 150);
        UIText(sfont, resx * 0.5f, resy * 0.5f, "ファイルを選んでください", white, 1);
    }
    if (Editor.Estimating) {
        UIBox({ 0, 0, resx, resy }, black, 150);
        UIText(sfont, resx * 0.5f, resy * 0.5f, "音源を解析しています...", white, 1);
    }
#endif
    if (Editor.WaveAnalyzing) {
        UIBox({ 0, 0, resx, resy }, black, 150);
        UIText(sfont, resx * 0.5f, resy * 0.5f, "波形の打音を解析しています...", white, 1);
    }
}

// 文字入力欄: 入力中の文字・カーソル・変換中の文字を描く (変換の候補の一覧は OS の IME が出す)
void Game::DrawTextInput(int x,int y,int handle) {
    sys::DrawTextInput(handle, (float)x, (float)y);
}

void Game::EditorDrawKeyInput(int x, int y, int handle) {
    sys::DrawTextInput(handle, (float)x, (float)y, gfx::Rgb(245, 245, 250), gfx::Rgb(255, 210, 70));
}

void Game::EditorDrawFields() {
#ifndef __ANDROID__
    const auto& sfont = EditorFont();
    const float resx = EditorResX(), resy = EditorResY(), lh = EditorLine();
    const auto black = gfx::Rgb(0, 0, 0), white = gfx::Rgb(255, 255, 255), gray = gfx::Rgb(150, 150, 150), accent = gfx::Rgb(255, 200, 40);
    if (Editor.FormOpen) {
        const UIRect p = EditorFieldsRect();
        UIBox({ 0, 0, resx, resy }, black, 140); UIBox(p, gfx::Rgb(18, 20, 32), 250); UIBox(p, accent, 255, false);
        UIText(sfont, p.L + 16, p.T + lh * 0.8f, Editor.FormTitle + "  (Tab: 次の欄)", white);
        for (int i = 0; i < (int)Editor.FormFields.size(); ++i) {
            const auto box = EditorFieldRect(i);
            UIText(sfont, p.L + 16, (box.T + box.B) * 0.5f, FitText(Editor.FormFields[i].Label, sfont.Handle, box.L - p.L - 24, false), white);
            UIBox(box, gfx::Rgb(36, 40, 54), 255); UIBox(box, i == Editor.FormActive ? accent : gray, 255, false);
            if (!Editor.FormFields[i].Choices.empty()) {
                UIText(sfont, box.L + 12, (box.T + box.B) * 0.5f, "◀", accent);
                UIText(sfont, (box.L + box.R) * 0.5f, (box.T + box.B) * 0.5f, EditorFieldValue(i), white, 1);
                UIText(sfont, box.R - 12, (box.T + box.B) * 0.5f, "▶", accent, 2);
            }
            else if (i == Editor.FormActive) {
                gfx::SetClip((int)box.L + 8, (int)box.T, (int)box.R - 8, (int)box.B);
                EditorDrawKeyInput((int)box.L + 10, (int)((box.T + box.B - sfont.Size) * 0.5f), Editor.FormFields[i].Handle);
                gfx::ResetClip();
            }
            else { UIText(sfont, box.L + 10, (box.T + box.B) * 0.5f, FitText(EditorFieldValue(i), sfont.Handle, box.R - box.L - 20, false), white); }
        }
        for (int i = 0; i < 2; ++i) {
            const auto button = EditorFieldsButton(i); UIBox(button, i == 0 ? accent : gfx::Rgb(60, 64, 84), 240);
            UIText(sfont, (button.L + button.R) * 0.5f, (button.T + button.B) * 0.5f, i == 0 ? "適用 (Enter)" : "キャンセル (Esc)", white, 1);
        }
    }
#endif
}

unsigned int Game::EditorNoteColor(char type) {
    switch (type) {
    case '1': case '3': return gfx::Rgb(235, 72, 52);
    case '2': case '4': return gfx::Rgb(64, 170, 235);
    case '5': case '6': return gfx::Rgb(250, 200, 40);
    case '7': case '9': return gfx::Rgb(250, 130, 40);
    case '8': return gfx::Rgb(200, 200, 200);
    default: return gfx::Rgb(200, 120, 255);
    }
}

int Game::EditorNoteImage(char type) {
    switch (type) {
    case '1': return 1; case '2': return 2; case '3': return 3; case '4': return 4;
    case '5': return 5; case '6': return 8; case '7': return 11; case '8': return 7; case '9': return 13;
    default: return -1;
    }
}

bool Game::EditorDrawSkinNote(float x, float cy, float lane_h, int index, int alpha) {
    const auto& img = Skin.Base->Playing.Image.Note;
    if (index < 0 || index >= (int)img.Handles.size() || img.Size.Height <= 0) { return false; }
    const float h = lane_h * 1.2f, w = h * img.Size.Width / img.Size.Height;
    gfx::SetBlend(gfx::Blend::Alpha, alpha);
    gfx::DrawTexture(img.Handles[index], x - w * 0.5f, cy - h * 0.5f, x + w * 0.5f, cy + h * 0.5f);
    gfx::SetBlend(gfx::Blend::None);
    return true;
}

void Game::EditorDrawNote(float x, float cy, float lane_h, char type, int alpha) {
    if (EditorDrawSkinNote(x, cy, lane_h, EditorNoteImage(type), alpha)) { return; }
    const bool big = type == '3' || type == '4' || type == '6' || type == '9';
    const float r = lane_h * (big ? 0.42f : 0.3f) * (type == '8' ? 0.6f : 1.0f);
    gfx::SetBlend(gfx::Blend::Alpha, alpha);
    gfx::Circle(x, cy, r, 32, EditorNoteColor(type), true);
    gfx::Circle(x, cy, r, 32, gfx::Rgb(255, 255, 255), false, 2.0f);
    gfx::SetBlend(gfx::Blend::None);
}

void Game::EditorDrawRollBody(float x0, float x1, float cy, float lane_h, char type) {
    const auto& img = Skin.Base->Playing.Image.Note;
    const int body = type == '6' ? 9 : 6;
    if (x1 > x0 && body < (int)img.Handles.size() && img.Size.Height > 0 && (type == '5' || type == '6')) {
        const float h = lane_h * 1.2f;
        gfx::DrawTexture(img.Handles[body], x0, cy - h * 0.5f, x1, cy + h * 0.5f);
        return;
    }
    UIBox({ x0, cy - lane_h * 0.22f, x1, cy + lane_h * 0.22f }, EditorNoteColor(type), 120);
}

void Game::EditorDrawGrid(const FontData& sfont) {
    const auto* course = EditorCourse();
    if (course == nullptr) { return; }
    const unsigned int white = gfx::Rgb(255, 255, 255), gray = gfx::Rgb(150, 150, 150), accent = gfx::Rgb(255, 200, 40);
    const int count = (int)course->Measures.size();
    const float noteHeight = EditorGridNoteHeight();
    const bool jiroMap = EditorJiroPreviewEnabled();
    const EditorTimeline* mapTiming = jiroMap ? &EditorTimelineCached() : nullptr;

    // 表示より前の小節で始まった連打と、各小節の頭の BPM
    double bpm = 120;
    if (const auto v = tja::Document::GetValue(Editor.Doc.Header, "BPM"); !v.empty()) { bpm = std::atof(v.c_str()); }
    bool rolling = false;
    bool gogo = false;
    char rolltype = '5';
    for (int m = 0; m < std::min(Editor.Top, count); ++m) {
        for (const auto& c : course->Measures[m].Commands) {
            if (tja::StartsWithKey(c.Text, "#BPMCHANGE")) { bpm = EditorCommandValue(c.Text, 10); }
            if (tja::StartsWithKey(c.Text, "#GOGOSTART")) { gogo = true; }
            if (tja::StartsWithKey(c.Text, "#GOGOEND")) { gogo = false; }
        }
        for (const auto& n : course->Measures[m].Notes) {
            if (n.Type == '5' || n.Type == '6' || n.Type == '7' || n.Type == '9') { rolling = true; rolltype = n.Type; }
            else if (n.Type == '8') { rolling = false; }
        }
    }

    // 置く位置のマウスカーソル
    int hm = -1, hs = -1;
    EditorHitLane(PointerPrev.X, PointerPrev.Y, hm, hs);

    for (int row = 0; row < EditorRows; ++row) {
        const int m = EditorRowMeasure(row);
        if (m < 0 || m >= count) { break; }
        const auto& measure = course->Measures[m];
        const UIRect lane = EditorLane(row);
        const float cy = (lane.T + lane.B) * 0.5f, lh = lane.B - lane.T;
        const auto* registration = EditorFoldAt(m) ? EditorFoldAt(m) : EditorOpenFoldAt(m);
        if (registration && registration->first == m) {
            const auto remove = EditorFoldDeleteButton(row);
            UIBox(remove, gfx::Rgb(116, 48, 60), 255);
            UIText(sfont, (remove.L + remove.R) * 0.5f, (remove.T + remove.B) * 0.5f, "×", white, 1);
        }
        // 折りたたんだ範囲: 1 本の帯にまとめる (クリックで開く)
        if (const auto* f = EditorFoldAt(m)) {
            size_t cmds = 0, notes = 0;
            for (int k = f->first; k <= f->second; ++k) {
                cmds += course->Measures[k].Commands.size(); notes += course->Measures[k].Notes.size();
                for (const auto& c : course->Measures[k].Commands) { if (tja::StartsWithKey(c.Text, "#BPMCHANGE")) { bpm = EditorCommandValue(c.Text, 10); } }
            }
            const UIRect band{ lane.L, cy - lh * 0.3f, lane.R, cy + lh * 0.3f };
            UIBox(band, gfx::Rgb(70, 60, 110), 230);
            UIBox(band, gfx::Rgb(150, 130, 220), 200, false);
            UIText(sfont, EditorGridArea().L, cy, std::to_string(f->first + 1) + "-" + std::to_string(f->second + 1), white);
            UIText(sfont, band.L + 12, cy, FitText("▶ " + std::to_string(f->second - f->first + 1) + " 小節を折りたたみ中 (命令 " + std::to_string(cmds) + "・音符 " + std::to_string(notes) + ")  クリックで開く", sfont.Handle, band.R - band.L - 24, false), white);
            rolling = false;
            for (int k = f->first; k <= f->second; ++k) {
                for (const auto& c : course->Measures[k].Commands) {
                    if (tja::StartsWithKey(c.Text, "#GOGOSTART")) { gogo = true; }
                    if (tja::StartsWithKey(c.Text, "#GOGOEND")) { gogo = false; }
                }
            }
            continue;
        }

        // 小節の頭の #BPMCHANGE はこの小節の BPM として表示する
        for (const auto& c : measure.Commands) {
            if (c.Num == 0 && tja::StartsWithKey(c.Text, "#BPMCHANGE")) { bpm = EditorCommandValue(c.Text, 10); }
        }
        const float labelx = EditorGridArea().L;
        std::string measureLabel = std::to_string(m + 1);
        if (mapTiming) { measureLabel += "  " + FormatNumber(mapTiming->TimeAt(m, 0) / 1000.0, 3) + "s"; }
        UIText(sfont, labelx, lane.T + sfont.Size * 0.6f, mapTiming ? FitText(measureLabel, sfont.Handle, EditorLabelWidth() - 8.0f, false) : measureLabel, m == Editor.CursorMeasure ? accent : white);
        if (const auto* registered = EditorOpenFoldAt(m); registered && registered->first == m) {
            const auto button = EditorFoldButton(row);
            UIBox(button, gfx::Rgb(70, 60, 110), 230);
            UIText(sfont, (button.L + button.R) * 0.5f, (button.T + button.B) * 0.5f, "▼", white, 1);
        }
        const float labelRight = lane.L;
        UIText(sfont, labelx, lane.B - sfont.Size * 0.6f, FitText("BPM " + FormatNumber(bpm, bpm == std::floor(bpm) ? 0 : 2), sfont.Handle, labelRight - labelx - 8.0f, false), gray);

        gfx::SetClip((int)(EditorGridArea().L+EditorLabelWidth()-noteHeight*.6f), (int)EditorGridArea().T, (int)EditorGridArea().R, (int)EditorGridArea().B);
        UIBox(lane, gfx::Rgb(50, 50, 58), 255);
        // スキンのレーンの画像を敷く (無ければ単色)
        if (const auto& laneimg = Skin.Base->Playing.Image.Lane; !laneimg.Handles.empty()) {
            gfx::SetBlend(gfx::Blend::Alpha, 170);
            gfx::DrawTexture(laneimg.Handles[0], lane.L, lane.T, lane.R, lane.B);
            gfx::SetBlend(gfx::Blend::None);
        }
        // グリッド (拍の線を明るく)
        double gogoFrom = 0;
        for (const auto& c : measure.Commands) {
            if (!tja::StartsWithKey(c.Text, "#GOGOSTART") && !tja::StartsWithKey(c.Text, "#GOGOEND")) { continue; }
            const double p = std::clamp((double)c.Num / std::max<int64_t>(c.Den, 1), 0.0, 1.0);
            if (gogo) { UIBox({ EditorX(lane, gogoFrom), lane.T, EditorX(lane, p), lane.B }, gfx::Rgb(255, 125, 20), 100); }
            gogo = tja::StartsWithKey(c.Text, "#GOGOSTART");
            gogoFrom = p;
        }
        if (gogo) { UIBox({ EditorX(lane, gogoFrom), lane.T, lane.R, lane.B }, gfx::Rgb(255, 125, 20), 100); }
        const int div = EditorDivOf(m);      // この小節のグリッドの数 (#MEASURE の長さに合わせる)
        const int beat = Editor.Division % 4 == 0 ? Editor.Division / 4 : 0;
        for (int k = 0; k <= div; ++k) {
            const float x = EditorX(lane, (double)k / div);
            const bool strong = k == 0 || k == div;
            const bool beatline = beat > 0 && k % beat == 0;
            gfx::Line(x, lane.T, x, lane.B, strong ? white : beatline ? gfx::Rgb(130, 130, 150) : gfx::Rgb(80, 80, 92), strong ? 2.0f : 1.0f);
        }
        if (Editor.Selecting) {
            const auto [a, b] = EditorSelection();
            if (a.Measure <= m && m <= b.Measure) {
                const double from = m == a.Measure ? (double)a.Num / a.Den : 0.0;
                const double to = m == b.Measure ? (double)b.Num / b.Den + 0.5 / div : 1.0;
                UIBox({ EditorX(lane, from), lane.T, EditorX(lane, std::min(to, 1.0)), lane.B }, gfx::Rgb(90, 150, 255), 90);
            }
        }
        if (m == Editor.CursorMeasure) {
            const float x = EditorX(lane, (double)Editor.CursorSlot / EditorDivOf(Editor.CursorMeasure));
            gfx::Line(x, lane.T - 4, x, lane.B + 4, accent, 3.0f);
        }

        // 連打の帯
        const bool rollingAtStart = rolling;
        const char rolltypeAtStart = rolltype;
        float rollstart = rolling ? lane.L : -1.0f;
        for (const auto& n : measure.Notes) {
            const float x = EditorX(lane, (double)n.Num / n.Den);
            if (n.Type == '5' || n.Type == '6' || n.Type == '7' || n.Type == '9') { rolling = true; rolltype = n.Type; rollstart = x; }
            else if (n.Type == '8' && rolling) {
                EditorDrawRollBody(rollstart, x, cy, noteHeight, rolltype);
                rolling = false;
                rollstart = -1.0f;
            }
        }
        if (rolling && rollstart >= 0) { EditorDrawRollBody(rollstart, lane.R, cy, noteHeight, rolltype); }

        char activeRoll = rollingAtStart ? rolltypeAtStart : '0';
        std::vector<char> rollTypes;
        rollTypes.reserve(measure.Notes.size());
        for (const auto& n : measure.Notes) {
            if (n.Type == '5' || n.Type == '6' || n.Type == '7' || n.Type == '9') { activeRoll = n.Type; }
            rollTypes.push_back(activeRoll);
            if (n.Type == '8') { activeRoll = '0'; }
        }
        // 演奏画面と同じく後の音符から描き、先の音符を手前にする。
        // 連打終端の種類は譜面順に確定しておく。
        for (size_t i=measure.Notes.size(); i-- > 0;) {
            const auto& n=measure.Notes[i];
            const char activeRoll=rollTypes[i];
            const float x = EditorX(lane, (double)n.Num / n.Den);
            if (n.Type == '8') {
                if (activeRoll == '6') {
                    if (!EditorDrawSkinNote(x, cy, noteHeight, 10, 255)) { EditorDrawNote(x, cy, noteHeight, '8', 255); }
                }
                else if (activeRoll != '7' && activeRoll != '9') { EditorDrawNote(x, cy, noteHeight, '8', 255); }
                continue;
            }
            EditorDrawNote(x, cy, noteHeight, n.Type, 255);
            if(n.Type=='7'||n.Type=='9') {
                const auto& counts=EditorTimelineCached().BalloonCounts;
                const auto count=counts.find({m,n.Num,n.Den});
                UIText(sfont,x,cy,std::to_string(count==counts.end()?5:count->second),white,1);
            }
            if (n.Type < '1' || n.Type > '9') { UIText(sfont, x, cy, std::string(1, n.Type), white, 1); }
        }
        if (hm == m && hs >= 0 && !Editor.Editing && Editor.Panel == EditorState::PanelType::None) {
            const float x = EditorX(lane, (double)hs / div);
            if (Editor.Palette != '0') { EditorDrawNote(x, cy, noteHeight, Editor.Palette, 110); }     // 消しゴムは左クリックでは使わないので印を出さない
        }
        for (const auto& c : measure.Commands) {
            if (c.Num != 0 && tja::StartsWithKey(c.Text, "#BPMCHANGE")) { bpm = EditorCommandValue(c.Text, 10); }
        }
        gfx::ResetClip();
    }
    // 疑似再生の位置
    if (Editor.Preview) {
        const auto& tl = EditorTimelineCached();
        int pm = 0;
        double pp = 0;
        if (tl.PosAt(EditorPreviewNow(), pm, pp) && EditorMeasureRow(pm) >= 0 && !EditorFoldAt(pm)) {
            const UIRect lane = EditorLane(EditorMeasureRow(pm));
            const float x = EditorX(lane, pp);
            gfx::Line(x, lane.T - 6, x, lane.B + 6, gfx::Rgb(80, 255, 140), 3.0f);
        }
    }
    // 命令のラベル
    for (const auto& hit : EditorCommandRects()) {
        const auto& cmd = course->Measures[hit.Measure].Commands[hit.Index];
        UIBox(hit.Rect, gfx::Rgb(70, 60, 110), 230);
        UIText(sfont, hit.Rect.L + 6, (hit.Rect.T + hit.Rect.B) * 0.5f, FitText(cmd.Text, sfont.Handle, hit.Rect.R - hit.Rect.L - 10, false), white);
        gfx::Line(hit.Rect.L, hit.Rect.B, hit.Rect.L, EditorLane(EditorMeasureRow(hit.Measure)).T, gfx::Rgb(150, 130, 220), 1.0f);
    }
    // スクロールバー
    const UIRect area = EditorGridArea();
    if (count > EditorRows) {
        const float h = area.B - area.T;
        UIBox({ area.R - 4, area.T + h * Editor.Top / count, area.R, area.T + h * std::min(count, Editor.Top + EditorRows) / count }, white, 160);
    }
}
