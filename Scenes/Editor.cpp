// 譜面制作: 開始と終了・毎フレームの入力処理
#include "../Game.hpp"

double Game::EditorCommandValue(const std::string& text, size_t keylength) {
    if (text.size() <= keylength) { return 0.0; }
    return std::atof(std::string(tja::Trim(std::string_view(text).substr(keylength))).c_str());
}

void Game::EditorMessage(std::string text) {
    Editor.Message = std::move(text);
    Editor.MessageUntil = std::chrono::steady_clock::now() + std::chrono::seconds(4);
}

tja::Course* Game::EditorCourse() {
    return Editor.Open && Editor.Course >= 0 && Editor.Course < (int)Editor.Doc.Courses.size() ? &Editor.Doc.Courses[Editor.Course] : nullptr;
}

int Game::EditorMeasureCount() {
    const auto* c = EditorCourse();
    return c != nullptr ? (int)c->Measures.size() : 0;
}

void Game::EditorChange() {
    ++Editor.Revision;
    EditorStopPreview();
    Editor.Undo.push_back({ Editor.Doc, Editor.Folds, Editor.Course, Editor.OpenFolds });
    if (Editor.Undo.size() > 200) { Editor.Undo.erase(Editor.Undo.begin()); }
    Editor.Redo.clear();
    Editor.Dirty = true;
}

void Game::EditorClamp() {
    const int n = std::max(EditorMeasureCount(), 1);
    Editor.Course = std::clamp(Editor.Course, 0, std::max((int)Editor.Doc.Courses.size() - 1, 0));
    Editor.CursorMeasure = std::clamp(Editor.CursorMeasure, 0, n - 1);
    Editor.CursorSlot = std::clamp(Editor.CursorSlot, 0, EditorDivOf(Editor.CursorMeasure) - 1);
    Editor.Top = std::clamp(Editor.Top, 0, std::max(n - 1, 0));
    EditorNormalizeFolds();
    EditorReveal(Editor.CursorMeasure);     // カーソルの小節は開いて見えるようにする
    EditorShowCursorPage();                 // 横のページもカーソルの位置に合わせる
}

void Game::EditorInit() {
    if (Editor.Testing) {
        // テストプレイから戻った
        Editor.Testing = false;
        Config.TrainingMode = Editor.SavedTraining;
        Config.AutoPlay = Editor.SavedAutoPlay;
        Training.Init();
        Chart.Init(true);
        Editor.TestText.clear();
    }
    if (!Editor.Open) { Editor.BrowseList = autosave::List(EditorAutoSaveFolder()); }
    PointerPrev.Left = PointerPrev.Right = true;
#ifndef __ANDROID__
    sys::ShowCursor(true);
#endif
}

void Game::EditorEnd() {
    EditorStopPreview();
    EditorFinishFields(false);
#ifndef __ANDROID__
    if (Editor.Editing) {
        sys::EndTextInput(Editor.EditHandle);
        Editor.Editing = false;
    }
    if (!Editor.Testing) {
        sys::ShowCursor(!Config.FullScreen);
    }
#endif
    if (Editor.Rescan && !Editor.Testing) {
        Editor.Rescan = false;
        EnumChart(Config.SongDirectories);
    }
}

bool Game::EditorHitLane(int x, int y, int& measure, int& slot) {
    measure = slot = -1;
    for (int row = 0; row < EditorRows; ++row) {
        const UIRect lane = EditorLane(row);
        const UIRect hit{ std::max(lane.L - 8,EditorGridArea().L+EditorLabelWidth()), lane.T - 4, std::min(lane.R + 8,EditorGridArea().R), lane.B + 4 };
        const int m = EditorRowMeasure(row);
        if (!hit.Contains(x, y) || m < 0 || EditorFoldAt(m)) { continue; }
        measure = m;
        slot = std::clamp((int)std::lround((x - lane.L) / (lane.R - lane.L) * EditorDivOf(measure)), 0, EditorDivOf(measure) - 1);
        return true;
    }
    return false;
}

void Game::EditorProc() {
    auto Back = [&] { NowScene = EditorReturnScene; };
    EditorAutoSave(false);
    if (Editor.WaveAnalyzing) {
        if (!Editor.WaveTask.valid() || Editor.WaveTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { return; }
        Editor.WaveAnalyzing = false;
        try { EditorApplyWaveAlign(Editor.WaveTask.get(), Editor.WaveToleranceMs); }
        catch (const std::exception& e) { EditorMessage(std::string("波形解析に失敗しました: ") + e.what()); }
        return;
    }
    EditorUpdatePreview();
#ifdef __ANDROID__
    if (Editor.PickerPending) {
        const auto picked = AndroidPollEditorPicker();
        if (!picked) { return; }
        Editor.PickerPending = false;
        PointerPrev.Left = PointerPrev.Right = true;
        if (!picked->empty()) {
            const fs::path path = U8ToPath(*picked);
            if (Editor.PickerKind == 1) { EditorOpen(path); }
            else if (EditorCourse() && (Editor.PickerKind == 4 || Editor.PickerKind == 5)) {
                EditorChange();
                tja::Document::SetValue(Editor.Doc.Header, Editor.PickerKind == 4 ? "WAVE" : "BGMOVIE", EditorWaveValue(path, Editor.Path.parent_path()));
            }
        }
        return;
    }
#endif

#ifndef __ANDROID__
    // ---- ファイル選択ダイアログ ----
    if (Editor.Picker) {
        if (!Editor.Picker->Done) { return; }
        const std::wstring result = Editor.Picker->Result;
        const int kind = Editor.PickerKind;
        Editor.Picker.reset();
        PointerPrev.Left = PointerPrev.Right = true;
        Input::GetInstance().ResyncKeys();
        if (kind == 1 && !result.empty()) { EditorOpen(fs::path(result)); }
        else if (kind == 2 && !result.empty()) {
            Editor.NewPath = fs::path(result);
            EditorPick(3, false, true, Editor.NewPath.parent_path(), L"");     // 続けて音源を選ぶ (キャンセルで音源なし)
        }
        else if (kind == 3) { EditorNewChart(Editor.NewPath, result.empty() ? fs::path() : fs::path(result)); }
        else if ((kind == 4 || kind == 5) && !result.empty() && EditorCourse() != nullptr) {
            EditorChange();
            tja::Document::SetValue(Editor.Doc.Header, kind == 4 ? "WAVE" : "BGMOVIE", EditorWaveValue(fs::path(result), Editor.Path.parent_path()));
        }
        return;
    }
#endif
    // ---- 自動推定の解析中 ----
    if (Editor.Estimating) {
        if (Editor.EstimateTask.valid() && Editor.EstimateTask.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { Editor.Estimate = Editor.EstimateTask.get(); }
            catch (const std::exception& e) { Editor.Estimating = false; EditorMessage(std::string("推定に失敗しました: ") + e.what()); return; }
            Editor.Estimating = false;
            if (Editor.Estimate.Ok) { Editor.Panel = EditorState::PanelType::Estimate; }
            else { EditorMessage("BPM を推定できませんでした (曲が短いか、拍がはっきりしません)"); }
            PointerPrev.Left = PointerPrev.Right = true;
        }
        return;
    }
    const PointerState pt = ReadPointer();
    if (Editor.Open && Editor.Recover) { EditorRecoverProc(pt); return; }

    if (Editor.FormOpen) {
#ifdef __ANDROID__
        const auto result = AndroidPollString("PollEditorFields");
        if (!result) { return; }
        const auto values = json::parse(*result, nullptr, false);
        if (values.is_array() && values.size() == Editor.FormFields.size() && std::ranges::all_of(values, [](const auto& value) { return value.is_string(); })) {
            EditorFinishFields(true, values.get<std::vector<std::string>>());
        } else { EditorFinishFields(false); }
#else
        int action = 0;
        if (pt.LeftPressed) {
            for (int i = 0; i < (int)Editor.FormFields.size(); ++i) {
                const auto box = EditorFieldRect(i);
                if (!box.Contains(pt.X, pt.Y)) { continue; }
                EditorFocusField(i);
                if (!Editor.FormFields[i].Choices.empty()) { EditorCycleField(i, pt.X < (box.L + box.R) * 0.5f ? -1 : 1); }
            }
            if (EditorFieldsButton(0).Contains(pt.X, pt.Y)) { action = 1; }
            if (EditorFieldsButton(1).Contains(pt.X, pt.Y)) { action = 2; }
        }
        const int handle = Editor.FormFields[Editor.FormActive].Handle;
        if (handle != -1 && sys::TextInputState(handle) != 0) { action = sys::TextInputState(handle); }
        Input::GetInstance().HitKeyProcess(VK_TAB, KeyState::Down, [&] { EditorFocusField(Editor.FormActive + ((__gotkeyboardinput[VK_SHIFT] & 1) ? -1 : 1)); });
        Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, [&] { action = 1; });
        Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { action = 2; });
        if (Editor.FormFields[Editor.FormActive].Handle == -1) {
            Input::GetInstance().HitKeyProcess(VK_LEFT, KeyState::Down, [&] { EditorCycleField(Editor.FormActive, -1); });
            Input::GetInstance().HitKeyProcess(VK_RIGHT, KeyState::Down, [&] { EditorCycleField(Editor.FormActive, 1); });
        }
        if (action) { EditorFinishFields(action == 1); }
#endif
        return;
    }
#ifndef __ANDROID__
    // ---- 文字入力中 ----
    if (Editor.Editing) {
        int state = sys::TextInputState(Editor.EditHandle);
        // ボタン: 決定 = Enter、キャンセル = Esc
        if (state == 0 && pt.LeftPressed) {
            if (EditorEditButton(0).Contains(pt.X, pt.Y)) { state = 1; }
            else if (EditorEditButton(1).Contains(pt.X, pt.Y)) { state = 2; }
        }
        if (state != 0) {
            if (state == 1) {
                const std::string buf = sys::TextInputString(Editor.EditHandle);
                auto done = std::move(Editor.OnEdit);
                sys::EndTextInput(Editor.EditHandle);
                Editor.EditHandle = 0;
                Editor.Editing = false;
                Input::GetInstance().ResyncKeys();
                if (done) { done(buf); }
                return;
            }
            sys::EndTextInput(Editor.EditHandle);
            Editor.EditHandle = 0;
            Editor.Editing = false;
            Editor.OnEdit = nullptr;
            Input::GetInstance().ResyncKeys();
        }
        return;
    }
#endif

    // ---- 開始画面 ----
    if (!Editor.Open) {
        auto Start = [&](int i) {
            Skin.Base->Title.SE.Don.Play();
#ifndef __ANDROID__
            if (i == 0) { EditorPick(2, true, false, EditorDefaultFolder(), L"新しい譜面.tja"); }   // 新しい譜面.tja
            else if (i == 1) { EditorPick(1, false, false, EditorDefaultFolder(), L""); }
            else { Back(); }
#else
            if (i == 0) {
                // 新しい譜面: 名前を入れると「最初の譜面フォルダ\名前\名前.tja」を作る (音源はヘッダーの WAVE か SONGURL の取得で)
                std::string name(strtrim(GetInputText("新しい譜面の名前")));
                for (char& c : name) { if (std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos) { c = '_'; } }
                if (name.empty()) { return; }
                const fs::path dir = EditorDefaultFolder() / U8ToPath(name);
                std::error_code ec;
                fs::create_directories(dir, ec);
                const fs::path path = dir / U8ToPath(name + ".tja");
                if (fs::exists(path, ec)) { EditorOpen(path); }
                else { EditorNewChart(path, fs::path()); }
            }
            else if (i == 1) { EditorPick(1, false, false, EditorDefaultFolder(), L""); }
            else { Back(); }
#endif
        };
        if (Editor.Browsing) { EditorBrowseProc(pt); return; }
        const bool recover = !Editor.BrowseList.empty();
        for (int i = 0; i < (recover ? 4 : 3); ++i) {
            if (!pt.LeftPressed || !EditorStartButton(i).Contains(pt.X, pt.Y)) { continue; }
            if (recover && i == 2) {
                Skin.Base->Title.SE.Don.Play();
                Editor.Browsing = true;
                Editor.BrowseTop = 0;
            }
            else { Start(i == 3 ? 2 : i); }
            return;
        }
#ifndef __ANDROID__
        Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, Back);
#else
        Touch.Process(TouchType::Other, Back, Skin.Base->ConfigMenu.Image.Back);
#endif
        return;
    }

    auto* course = EditorCourse();
    if (course == nullptr) { EditorClose(); return; }
#ifndef __ANDROID__
    const bool ctrl = (__gotkeyboardinput[VK_CONTROL] & 1) != 0;
#else
    const bool ctrl = false;
#endif

    // ---- パネル ----
    if (Editor.Panel != EditorState::PanelType::None) {
        const UIRect p = EditorPanelRect();
        if (pt.LeftPressed && !p.Contains(pt.X, pt.Y)) { Editor.Panel = EditorState::PanelType::None; return; }
        if (Editor.Panel == EditorState::PanelType::Estimate) {
            if (pt.LeftPressed && EditorHeaderButton(0).Contains(pt.X, pt.Y)) {
                EditorApplyEstimate();
                Editor.Panel = EditorState::PanelType::None;
            }
            else if (pt.LeftPressed && EditorHeaderButton(1).Contains(pt.X, pt.Y)) {
                Editor.Panel = EditorState::PanelType::None;
            }
#ifndef __ANDROID__
            Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, [&] { EditorApplyEstimate(); Editor.Panel = EditorState::PanelType::None; });
            Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { Editor.Panel = EditorState::PanelType::None; });
#endif
            return;
        }
        if (Editor.Panel == EditorState::PanelType::Grid) {
            const auto choices = EditorGridPanelChoices();
            for (int i = 0; i < (int)choices.size() + 3; ++i) {
                if (!EditorPanelRow(i, 4).Contains(pt.X, pt.Y)) { continue; }
                if (i > (int)choices.size()) {
                    if (pt.LeftPressed) {
                        const int last = ((int)EditorGridChoices().size() - 1) / EditorGridsPerPage;
                        Editor.GridPage = std::clamp(EditorGridPageIndex() + (i == (int)choices.size() + 1 ? -1 : 1), 0, last);
                    }
                    return;
                }
                if (i == (int)choices.size()) {
                    if (pt.LeftPressed) {
                        Editor.Panel = EditorState::PanelType::None;
                        EditorBeginFields("任意のグリッド分割数", { { "分割数 (1～4096)", std::to_string(Editor.Division) } }, [this](const auto& values) {
                            int division = 0; const auto value = tja::Trim(values[0]);
                            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), division);
                            if (parsed.ec != std::errc() || parsed.ptr != value.data() + value.size()) { EditorMessage("分割数は整数で入力してください"); return; }
                            EditorAddGrid(division);
                        });
                    }
                    return;
                }
                const int g = choices[i];
                if (pt.LeftPressed && !EditorDefaultGrid(g) && EditorGridDeleteButton(i).Contains(pt.X, pt.Y)) {
                    EditorRemoveGrid(g); return;
                }
                if (pt.LeftPressed) {
                    EditorSelectDivision(g);
                    Editor.Panel = EditorState::PanelType::None;
                    return;
                }
                if (pt.RightPressed) {
                    auto grids = EditorGridList();
                    if (auto it = std::ranges::find(grids, g); it != grids.end()) {
                        if (grids.size() <= 1) { EditorMessage("よく使う分割は 1 つ以上必要です"); return; }
                        grids.erase(it);
                    }
                    else { grids.push_back(g); }
                    std::ranges::sort(grids);
                    Config.EditorGrids = grids;
                    Config.Write();
                    return;
                }
            }
        }
        if (Editor.Panel == EditorState::PanelType::Check) { EditorCheckProc(pt); if (Editor.Panel != EditorState::PanelType::Check) { return; } }
        else if (Editor.Panel == EditorState::PanelType::Gimmick) {
            const auto& list = EditorGimmicks();
            for (int i = 0; i < (int)list.size(); ++i) {
                if (pt.LeftPressed && EditorGimmickLayout().Items[i].Contains(pt.X, pt.Y)) {
                    Editor.Panel = EditorState::PanelType::None;
                    if (list[i].Default[0] == '\0') { EditorInsertGimmick(i, ""); }
                    else {
                        EditorEditGimmickField(i);
                    }
                    return;
                }
            }
        }
        else if (Editor.Panel == EditorState::PanelType::Commands) {
            const auto& list = EditorCommandTemplates();
            for (int i = 0; i < (int)list.size(); ++i) {
                if (pt.LeftPressed && EditorCommandLayout().Items[i].Contains(pt.X, pt.Y)) {
                    Editor.Panel = EditorState::PanelType::None;
                    const std::string text = list[i].second;
                    if (text == "uniform-scroll") { EditorBeginUniformScroll(); }
                    else if (text.find('>') != std::string::npos) { EditorBeginGradient(); }
                    else if (text.find(' ') == std::string::npos && text != "#") { EditorInsertCommand(text); }
                    else { EditorEditCommandValues(text, [this](const std::string& s) { EditorInsertCommand(s); }); }
                    return;
                }
            }
        }
        else if (Editor.Panel == EditorState::PanelType::Header) {
            const auto& fields = EditorHeaderFields();
            for (int i = 0; i < (int)fields.size(); ++i) {
                const auto f = fields[i];
                if (pt.LeftPressed && (std::string_view(f.Key) == "TITLE" || std::string_view(f.Key) == "SUBTITLE")
                    && EditorHeaderVisibilityButton(i).Contains(pt.X, pt.Y)) {
                    EditorToggleHeaderVisibility(f.Key);
                    return;
                }
                if (pt.LeftPressed && std::string(f.Key) == "WAVE" && EditorWaveButton(i).Contains(pt.X, pt.Y)) {
                    EditorPick(4, false, true, Editor.Path.parent_path(), L"");
                    return;
                }
                if (pt.LeftPressed && std::string(f.Key) == "BGMOVIE" && EditorWaveButton(i).Contains(pt.X, pt.Y)) {
                    EditorPick(5, false, false, Editor.Path.parent_path(), L"");
                    return;
                }
                if (pt.LeftPressed && std::string(f.Key) == "SONGURL" && EditorWaveButton(i).Contains(pt.X, pt.Y)) {
                    EditorFetchSong();
                    return;
                }
                if (pt.LeftPressed && std::string(f.Key) == "MOVIEURL" && EditorWaveButton(i).Contains(pt.X, pt.Y)) {
                    EditorFetchMovie();
                    return;
                }
                if (pt.LeftPressed && EditorPanelRow(i, 2).Contains(pt.X, pt.Y)) {
                    auto& lines = f.CourseField ? course->Header : Editor.Doc.Header;
                    std::string initial = tja::Document::GetValue(lines, f.Key);
                    if (initial.empty() && (std::string_view(f.Key) == "SONGVOL" || std::string_view(f.Key) == "SEVOL")) { initial = "100"; }
                    EditorBeginEdit(f.Key, initial, [this, f](const std::string& s) {
                        EditorChange();
                        auto& target = f.CourseField ? EditorCourse()->Header : Editor.Doc.Header;
                        std::string value(strtrim(s));
                        // WAVE に絶対パスを書いた時も、譜面からの相対パスにする (ゲームのフォルダの外なら複製する)
                        if (std::string(f.Key) == "WAVE" && !value.empty()) {
                            std::error_code ec;
                            const fs::path p = U8ToPath(value);
                            if (p.is_absolute() && fs::is_regular_file(p, ec)) { value = EditorWaveValue(p, Editor.Path.parent_path()); }
                        }
                        tja::Document::SetValue(target, f.Key, value);
                    });
                    return;
                }
            }
            if (pt.LeftPressed && EditorHeaderButton(0).Contains(pt.X, pt.Y)) {
                // まだ無いコースを追加する
                static const char* names[] = { "Edit", "Oni", "Hard", "Normal", "Easy" };
                for (const char* name : names) {
                    bool used = false;
                    for (int c = 0; c < (int)Editor.Doc.Courses.size(); ++c) {
                        used = used || CourseIndexFromName(Editor.Doc.CourseName(c)) == CourseIndexFromName(name);
                    }
                    if (used) { continue; }
                    EditorChange();
                    tja::Course added;
                    added.Header = { std::string("COURSE:") + name, "LEVEL:1", "BALLOON:" };
                    added.Measures.resize(std::max<size_t>(course->Measures.size(), 1));
                    Editor.Doc.Courses.push_back(std::move(added));
                    Editor.Course = (int)Editor.Doc.Courses.size() - 1;
                    EditorClamp();
                    EditorMessage(std::string("コースを追加しました: ") + name);
                    return;
                }
                EditorMessage("追加できるコースがありません");
                return;
            }
            if (pt.LeftPressed && EditorHeaderButton(1).Contains(pt.X, pt.Y)) {
                if (Editor.Doc.Courses.size() <= 1) { EditorMessage("最後のコースは削除できません"); return; }
                EditorChange();
                Editor.Doc.Courses.erase(Editor.Doc.Courses.begin() + Editor.Course);
                EditorClamp();
                EditorMessage("コースを削除しました (Ctrl+Z で元に戻せます)");
                return;
            }
        }
#ifndef __ANDROID__
        Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { Editor.Panel = EditorState::PanelType::None; });
#endif
        return;
    }

    // ---- ボタン ----
    if (pt.LeftPressed) {
        for (auto& b : EditorButtons()) {
            if (b.Rect.Contains(pt.X, pt.Y)) {
                if(b.Icon!=EditorIcon::Save)Skin.Base->Title.SE.Ka.Play();
                b.Action();
                return;
            }
        }
    }

    // ---- 命令のラベル: クリックで編集、右クリックで削除 ----
    for (const auto& hit : EditorCommandRects()) {
        if (!hit.Rect.Contains(pt.X, pt.Y)) { continue; }
        if (pt.RightPressed) {
            auto& cmds = course->Measures[hit.Measure].Commands;
            const bool measureCommand = tja::StartsWithKey(cmds[hit.Index].Text, "#MEASURE");
            const std::vector<EditorFrac> before = measureCommand ? EditorMeasureFracs() : std::vector<EditorFrac>{};
            EditorChange();
            EditorMessage("命令を削除しました: " + cmds[hit.Index].Text);
            cmds.erase(cmds.begin() + hit.Index);
            if (measureCommand) { EditorKeepNotePositions(before); }
            return;
        }
        if (pt.LeftPressed) {
            const int m = hit.Measure, i = hit.Index;
            EditorEditCommandValues(course->Measures[m].Commands[i].Text, [this, m, i](const std::string& s) {
                auto& cmds = EditorCourse()->Measures[m].Commands;
                if (i >= (int)cmds.size()) { return; }
                const std::string t(strtrim(s));
                const bool measureCommand = tja::StartsWithKey(cmds[i].Text, "#MEASURE") || tja::StartsWithKey(t, "#MEASURE");
                const std::vector<EditorFrac> before = measureCommand ? EditorMeasureFracs() : std::vector<EditorFrac>{};
                EditorChange();
                if (t.empty()) { cmds.erase(cmds.begin() + i); }
                else { cmds[i].Text = t; }
                if (measureCommand) { EditorKeepNotePositions(before); }
            });
            return;
        }
    }

    // ---- 音符: 左クリックで置く (同じ音符ならもう一度で消す)、右クリックで消す ----
    int hm = -1, hs = -1;
#ifndef __ANDROID__
    const bool shift = (__gotkeyboardinput[VK_SHIFT] & 1) != 0;
#else
    const bool shift = false;
#endif
    if (EditorHitLane(pt.X, pt.Y, hm, hs) && pt.LeftPressed && (shift || Editor.SelectMode)) {
        // 1 回目の Shift+クリックで選択の始まり、2 回目以降で終わりを決める
        if (!Editor.Selecting) {
            Editor.CursorMeasure = hm;
            Editor.CursorSlot = hs;
            EditorBeginSelection();
        }
        Editor.CursorMeasure = hm;
        Editor.CursorSlot = hs;
        return;
    }
    // 折りたたんだ行をクリック: 開く
    if (pt.LeftPressed) {
        for (int row = 0; row < EditorRows; ++row) {
            const int m = EditorRowMeasure(row);
            const auto* f = m >= 0 ? EditorFoldAt(m) : nullptr;
            const UIRect lane = EditorLane(row);
            const auto* opened = m >= 0 ? EditorOpenFoldAt(m) : nullptr;
            if ((f || (opened && opened->first == m)) && EditorFoldDeleteButton(row).Contains(pt.X, pt.Y)) {
                EditorRemoveFoldRegistration(m); return;
            }
            if (f && UIRect{ EditorGridArea().L, lane.T - 4, lane.R + 8, lane.B + 4 }.Contains(pt.X, pt.Y)) {
                const auto range = *f;
                EditorToggleFold(m);
                EditorMessage(std::to_string(range.second - range.first + 1) + " 小節を開きました");
                return;
            }
            if (const auto* registered = EditorOpenFoldAt(m); registered && registered->first == m && EditorFoldButton(row).Contains(pt.X, pt.Y)) {
                EditorToggleFold(m);
                return;
            }
            // 小節番号の列: 横にスクロールしていても (レーンが左にずれていても) 列の幅全体で押せる
            if (m >= 0 && UIRect{ EditorGridArea().L, lane.T, EditorGridArea().L + EditorLabelWidth(), lane.B }.Contains(pt.X, pt.Y)) {
                Editor.CursorMeasure = m;
                Editor.CursorSlot = 0;
                Editor.Selecting = false;
                EditorShowCursorPage();
                if (Editor.Preview) { EditorStopPreview(); EditorTogglePreview(); }
                return;
            }
        }
    }
    if (EditorHitLane(pt.X, pt.Y, hm, hs)) {
        if (pt.LeftPressed || pt.RightPressed) {
            Editor.Selecting = false;
            Editor.CursorMeasure = hm;
            Editor.CursorSlot = hs;
            auto& measure = course->Measures[hm];
            // マウスで消すのは右クリックだけ。グリッドに乗っていない音符 (別の分割数で置いた音符など) も、マウスの近くにあれば消す
            if (pt.RightPressed && tja::Document::NoteAt(measure, hs, EditorDivOf(Editor.CursorMeasure)) == nullptr) {
                const UIRect lane = EditorLane(EditorMeasureRow(hm));
                const float radius = (lane.B - lane.T) * 0.45f;
                auto nearest = measure.Notes.end();
                float best = radius;
                for (auto it = measure.Notes.begin(); it != measure.Notes.end(); ++it) {
                    const float d = std::abs(EditorX(lane, (double)it->Num / std::max<int64_t>(it->Den, 1)) - (float)pt.X);
                    if (d <= best) { best = d; nearest = it; }
                }
                if (nearest != measure.Notes.end()) {
                    EditorChange();
                    measure.Notes.erase(nearest);
                    return;
                }
            }
            const auto* existing = tja::Document::NoteAt(measure, hs, EditorDivOf(Editor.CursorMeasure));
            const bool insertedBalloon=!existing || (existing->Type!='7' && existing->Type!='9');
            // 左クリックは置くだけ (同じ種類の音符があっても消さない。消しゴム (0) を選んでいる時は何もしない)
            const char type = pt.RightPressed ? '0' : Editor.Palette;
#ifndef __ANDROID__
            if (!pt.RightPressed && (type == '0' || (existing != nullptr && existing->Type == type))) { return; }
#endif
            if (!(type == '0' && existing == nullptr)) {
                EditorChange();
                char placed = type;
#ifdef __ANDROID__
                if (existing != nullptr && existing->Type == type) { placed = '0'; }
#endif
                tja::Document::SetNote(measure, hs, EditorDivOf(Editor.CursorMeasure), placed);
                if(placed=='7'||placed=='9') EditorBalloonPlaced(hm,hs,EditorDivOf(hm),insertedBalloon);
                if (placed != '0') { (placed == '2' || placed == '4' ? Skin.Base->Playing.SE.Ka : Skin.Base->Playing.SE.Don).Play(); }
            }
            return;
        }
    }
    if (pt.Wheel != 0) {
        if(shift) { EditorScrollHorizontal(-pt.Wheel); } else { EditorScrollRows(-pt.Wheel); }
#ifdef __ANDROID__
        // スクロールしたらカーソルも見えている小節へ
        if (EditorMeasureRow(Editor.CursorMeasure) < 0) { Editor.CursorMeasure = Editor.Top; Editor.CursorSlot = 0; }
#endif
    }

    // ---- キーボード・タッチ太鼓 ----
    auto PlaceAtCursor = [&](char type) {
        auto& measure = course->Measures[Editor.CursorMeasure];
        const auto* prior=tja::Document::NoteAt(measure,Editor.CursorSlot,EditorDivOf(Editor.CursorMeasure));
        const bool insertedBalloon=!prior || (prior->Type!='7'&&prior->Type!='9');
        if (type == '0' && tja::Document::NoteAt(measure, Editor.CursorSlot, EditorDivOf(Editor.CursorMeasure)) == nullptr) { return; }
        EditorChange();
        tja::Document::SetNote(measure, Editor.CursorSlot, EditorDivOf(Editor.CursorMeasure), type);
        if(type=='7'||type=='9') EditorBalloonPlaced(Editor.CursorMeasure,Editor.CursorSlot,EditorDivOf(Editor.CursorMeasure),insertedBalloon);
    };
    // 折りたたんだ範囲は 1 行として扱う: 入る時は折りたたんだ行 (範囲の始まり) に止まり、次の 1 回で抜ける
    auto StepMeasure = [&](int dir) {
        if (const auto* f = EditorFoldAt(Editor.CursorMeasure)) { Editor.CursorMeasure = dir > 0 ? f->second + 1 : f->first - 1; }
        else { Editor.CursorMeasure += dir; }
        Editor.CursorMeasure = std::clamp(Editor.CursorMeasure, 0, std::max(EditorMeasureCount() - 1, 0));
        if (const auto* g = EditorFoldAt(Editor.CursorMeasure)) { Editor.CursorMeasure = g->first; }
    };
    auto MoveSlot = [&](int dir) {
        if (EditorFoldAt(Editor.CursorMeasure)) {
            const int before = Editor.CursorMeasure;
            StepMeasure(dir);
            Editor.CursorSlot = dir < 0 && !EditorFoldAt(Editor.CursorMeasure) ? EditorDivOf(Editor.CursorMeasure) - 1 : 0;
            if (Editor.CursorMeasure == before) { Editor.CursorSlot = 0; }
            EditorClamp();
            return;
        }
        Editor.CursorSlot += dir;
        if (Editor.CursorSlot < 0) {
            if (Editor.CursorMeasure > 0) { StepMeasure(-1); Editor.CursorSlot = EditorFoldAt(Editor.CursorMeasure) ? 0 : EditorDivOf(Editor.CursorMeasure) - 1; }
            else { Editor.CursorSlot = 0; }
        }
        if (Editor.CursorSlot >= EditorDivOf(Editor.CursorMeasure)) {
            if (Editor.CursorMeasure + 1 < EditorMeasureCount()) { StepMeasure(1); Editor.CursorSlot = 0; }
            else { Editor.CursorSlot = EditorDivOf(Editor.CursorMeasure) - 1; }
        }
        EditorClamp();
    };
#ifdef __ANDROID__
    // レーンのタップを太鼓への打撃として二重処理しない。外部太鼓の操作は引き続き使える。
    TouchData editorInput;
    editorInput.ExternalPressed = Touch.ExternalPressed;
    editorInput.ProcessTaiko(TouchType::LeftKa, [&] { MoveSlot(-1); });
    editorInput.ProcessTaiko(TouchType::RightKa, [&] { MoveSlot(1); });
    editorInput.ProcessTaiko(TouchType::RightDon, [&] {
        if (Editor.SelectMode) { if (!Editor.Selecting) { EditorBeginSelection(); } return; }
        PlaceAtCursor(Editor.Palette);
        if (Editor.Palette != '0') { (Editor.Palette == '2' || Editor.Palette == '4' ? Skin.Base->Playing.SE.Ka : Skin.Base->Playing.SE.Don).Play(); }
        MoveSlot(1);
    });
    editorInput.ProcessTaiko(TouchType::LeftDon, [&] { if (Editor.SelectMode) { Editor.Selecting = false; return; } PlaceAtCursor('0'); });
#else
    if (ctrl) {
        Input::GetInstance().HitKeyProcess('S', KeyState::Down, [&] { EditorSave(); });
        // 長押しで続けて戻す・やり直す
        Input::GetInstance().HitKeyProcess('Z', KeyState::Down, [&] { EditorUndo(false); }, Config.KeyHoldProcInterval);
        Input::GetInstance().HitKeyProcess('Y', KeyState::Down, [&] { EditorUndo(true); }, Config.KeyHoldProcInterval);
        Input::GetInstance().HitKeyProcess('C', KeyState::Down, [&] { EditorCopy(false); });
        Input::GetInstance().HitKeyProcess('X', KeyState::Down, [&] { if (EditorCopy(true)) { Editor.Selecting = false; } });
        Input::GetInstance().HitKeyProcess('V', KeyState::Down, [&] { EditorPaste(); });
        return;
    }
    // Shift+矢印で範囲を選ぶ (矢印だけなら選択を解除して移動)
    auto Select = [&] { if (shift) { EditorBeginSelection(); } else { Editor.Selecting = false; } };
    // 休符 (0) の種類は無くした (音符は BackSpace / Delete で消す)
    if (Editor.Palette < '1' || Editor.Palette > '9') { Editor.Palette = '1'; }
    for (char c = '1'; c <= '9'; ++c) {
        Input::GetInstance().HitKeyProcess(c, KeyState::Down, [&] { Editor.Palette = c; });
        Input::GetInstance().HitKeyProcess(VK_NUMPAD0 + (c - '0'), KeyState::Down, [&] { Editor.Palette = c; });
    }
    Input::GetInstance().HitKeyProcess(VK_UP, KeyState::Down, [&] { Select(); StepMeasure(-1); EditorClamp(); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_DOWN, KeyState::Down, [&] { Select(); StepMeasure(1); EditorClamp(); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_LEFT, KeyState::Down, [&] { Select(); MoveSlot(-1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_RIGHT, KeyState::Down, [&] { Select(); MoveSlot(1); }, Config.KeyHoldProcInterval);
    // Enter: 置いて次のグリッドへ (長押しで続けて置く)。BackSpace: 1 つ前のグリッドへ戻ってその音符を消す (長押しで続けて消す)。
    // Delete: カーソルの位置の音符を消す
    Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, [&] { PlaceAtCursor(Editor.Palette); MoveSlot(1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_BACK, KeyState::Down, [&] { Editor.Selecting = false; MoveSlot(-1); PlaceAtCursor('0'); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_DELETE, KeyState::Down, [&] { PlaceAtCursor('0'); });
    Input::GetInstance().HitKeyProcess(VK_F5, KeyState::Down, [&] { EditorTestPlay(); });
    Input::GetInstance().HitKeyProcess(VK_SPACE, KeyState::Down, [&] { EditorTogglePreview(); });
    Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { EditorClose(); });
#endif
}
