// 譜面制作: ファイルの選択・開く・保存・自動保存と復元・新規作成・テストプレイ
#include "../Game.hpp"

#ifndef __ANDROID__
std::wstring Game::EditorFileDialog(HWND owner, bool save, bool audio, const std::wstring& folder, const std::wstring& name, bool video) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct ComScope { HRESULT Init; ~ComScope(){if(SUCCEEDED(Init))CoUninitialize();} } com{init};
    std::wstring result;
    IFileDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        const auto releaseDialog=[](IFileDialog* p){p->Release();};
        std::unique_ptr<IFileDialog,decltype(releaseDialog)> dialogGuard(dialog,releaseDialog);
        const COMDLG_FILTERSPEC tjafilter[] = { { L"譜面 (*.tja;*.osu)", L"*.tja;*.osu" } };
        const COMDLG_FILTERSPEC tjasavefilter[] = { { L"TJA譜面 (*.tja)", L"*.tja" } };
        const COMDLG_FILTERSPEC audiofilter[] = { { L"音源 (*.ogg;*.wav;*.mp3)", L"*.ogg;*.wav;*.mp3" } };
        const COMDLG_FILTERSPEC videofilter[] = { { L"動画 (*.mp4;*.webm;*.avi;*.wmv)", L"*.mp4;*.webm;*.avi;*.wmv" } };
        dialog->SetFileTypes(1, video ? videofilter : audio ? audiofilter : save ? tjasavefilter : tjafilter);
        if (!audio) { dialog->SetDefaultExtension(L"tja"); }
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST)
            | (save && !audio && !video ? FOS_STRICTFILETYPES : 0));
        if (!name.empty()) { dialog->SetFileName(name.c_str()); }
        if (!folder.empty()) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
                dialog->SetFolder(item);
                item->Release();
            }
        }
        if (SUCCEEDED(dialog->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                const auto releaseItem=[](IShellItem* p){p->Release();};
                std::unique_ptr<IShellItem,decltype(releaseItem)> itemGuard(item,releaseItem);
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) {
                    const auto freePath=[](wchar_t* p){CoTaskMemFree(p);};
                    std::unique_ptr<wchar_t,decltype(freePath)> pathGuard(path,freePath);
                    result = path;
                }
            }
        }
    }

    return result;
}

void Game::EditorPick(int kind, bool save, bool audio, const fs::path& folder, const std::wstring& name) {
    if (Editor.Picker) { return; }
    if (Config.FullScreen) {
        EditorMessage("フルスクリーンではファイルを選べません (ウィンドウモードにしてください)");
        return;
    }
    auto state = std::make_shared<FolderPickState>();
    Editor.Picker = state;
    Editor.PickerKind = kind;
    const HWND owner = ((HWND)sys::NativeWindow());
    const std::wstring dir = folder.wstring();
    std::thread([state, owner, save, audio, dir, name, kind] {
        try { state->Result = EditorFileDialog(owner, save, audio, dir, name, kind == 5); }
        catch (...) { state->Result.clear(); }
        state->Done = true;
        }).detach();
}

#endif
#ifndef __ANDROID__
#else
void Game::EditorPick(int kind, bool, bool audio, const fs::path& folder, const std::wstring&) {
    if (Editor.PickerPending) { return; }
    const fs::path dest = kind == 1 ? GetExecutablePath() / "Songs" / "Imported" : folder;
    Editor.PickerKind = kind;
    Editor.PickerPending = AndroidStartEditorPicker(kind == 5 ? "video/*" : audio ? "audio/*" : "*/*", PathToU8(dest));
    if (!Editor.PickerPending) { EditorMessage("ファイル選択を開けませんでした"); }
}

#endif
namespace {
    std::string EditorTimeText(int64_t seconds) {
        const std::time_t value = (std::time_t)seconds;
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &value);
#else
        localtime_r(&value, &tm);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y/%m/%d %H:%M", &tm);
        return text;
    }
    int64_t UnixNow() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    // TJA を読み、カーソルを置ける形 (コース・小節が 1 つ以上) にする
    std::optional<tja::Document> EditorParse(const std::string& raw) {
        TextLines text;
        text.LoadFromMemory(raw);
        if (text.lines.empty()) { return std::nullopt; }
        tja::Document doc = tja::Document::Parse(text.lines);
        if (doc.Courses.empty()) {
            tja::Course course;
            course.Header = { "COURSE:Oni", "LEVEL:1" };
            course.Measures.resize(16);
            doc.Courses.push_back(std::move(course));
        }
        // 小節の無いコース (#START の直後に #END) でもカーソルを置けるよう 1 小節は用意する
        for (auto& course : doc.Courses) {
            if (course.Measures.empty()) { course.Measures.resize(1); }
        }
        return doc;
    }
}

// ---- 自動保存と復元 ----
fs::path Game::EditorAutoSaveFolder() { return GetExecutablePath() / "autosave"; }

void Game::EditorAutoSave(bool now) {
    auto report = [&](std::string error) {
        if (!error.empty()) {
            Editor.AutoSaveRevision = 0;        // 次の機会にもう一度書く
            if (error != Editor.AutoSaveError) { EditorMessage("自動保存できません: " + error); }
        }
        Editor.AutoSaveError = std::move(error);
    };
    auto finish = [&] {
        std::string error;
        try { error = Editor.AutoSaveTask.get(); }
        catch (const std::exception& e) { error = e.what(); }
        report(std::move(error));
    };
    if (Editor.AutoSaveTask.valid()) {
        if (!now && Editor.AutoSaveTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { return; }
        finish();
    }
    if (!Editor.Open || !Editor.Dirty || Editor.Path.empty() || Editor.Revision == Editor.AutoSaveRevision) { Editor.AutoSaveWaiting = false; return; }
    const auto time = std::chrono::steady_clock::now();
    if (!now) {
        // 続けて編集している間も、3 秒ごとには書く
        if (!Editor.AutoSaveWaiting) { Editor.AutoSaveWaiting = true; Editor.AutoSaveAt = time + std::chrono::seconds(3); }
        if (time < Editor.AutoSaveAt) { return; }
    }
    Editor.AutoSaveWaiting = false;
    Editor.AutoSaveRevision = Editor.Revision;
    autosave::Entry entry{ Editor.Path, UnixNow(), Editor.WasSjis, Editor.Course, Editor.CursorMeasure, {} };
    Editor.AutoSaveTask = std::async(std::launch::async, [entry = std::move(entry), doc = Editor.Doc, folder = EditorAutoSaveFolder()]() mutable -> std::string {
        entry.Text = doc.Write();
        return autosave::Write(folder, entry) ? std::string() : std::string("書き込みできません (") + autosave::Utf8(folder) + ")";
    });
    if (now) { finish(); }
}

void Game::EditorAutoSaveFinish() {
    if (Editor.AutoSaveTask.valid()) {
        try { (void)Editor.AutoSaveTask.get(); } catch (...) {}
    }
}

void Game::EditorAutoSaveRemove() {
    EditorAutoSaveFinish();     // 消した後に書かれないように
    Editor.AutoSaveRevision = Editor.Revision;
    Editor.AutoSaveWaiting = false;
    if (!Editor.Path.empty()) { autosave::Remove(EditorAutoSaveFolder(), Editor.Path); }
}

void Game::EditorAutoSaveCheck() {
    Editor.Recover = autosave::Find(EditorAutoSaveFolder(), Editor.Path);
    if (!Editor.Recover) { return; }
    try {
        // 保存した直後に落ちた時など、ファイルと同じ内容なら尋ねない
        if (Editor.Doc.Write() == Editor.Recover->Text) { Editor.Recover.reset(); EditorAutoSaveRemove(); return; }
    }
    catch (const std::exception&) {}
    Editor.RecoverFileTime.clear();
    std::error_code ec;
    const auto written = fs::last_write_time(Editor.Path, ec);
    if (!ec) {
        const int64_t seconds = UnixNow() + std::chrono::duration_cast<std::chrono::seconds>(written - fs::file_time_type::clock::now()).count();
        Editor.RecoverFileTime = EditorTimeText(seconds) + (seconds > Editor.Recover->SavedAt ? "  ※ 自動保存より新しいファイルです" : "");
    }
}

// 今開いている譜面を自動保存の内容に置き換える (元に戻すで、ファイルの内容に戻せる)
bool Game::EditorRestore(const autosave::Entry& entry) {
    auto doc = EditorParse(entry.Text);
    if (!doc) { EditorMessage("自動保存を読み込めませんでした"); return false; }
    EditorStoreFolds();
    EditorChange();
    Editor.Doc = std::move(*doc);
    Editor.Course = std::clamp(entry.Course, 0, (int)Editor.Doc.Courses.size() - 1);
    EditorLoadFolds();
    Editor.CursorMeasure = entry.Measure;
    Editor.CursorSlot = 0;
    EditorClamp();
    EditorMessage("自動保存から復元しました (" + EditorTimeText(entry.SavedAt) + ")。譜面のファイルに残すには保存してください");
    return true;
}

void Game::EditorRecoverOpen(const autosave::Entry& entry) {
    std::error_code ec;
    if (fs::exists(entry.Path, ec)) {
        if (!EditorOpen(entry.Path)) { return; }
    }
    else {
        // 譜面のファイルがもう無い: 自動保存の内容だけで開く
        if (!EditorLoad(entry.Path, entry.Text)) { return; }
        Editor.WasSjis = entry.Sjis;
    }
    Editor.Recover.reset();
    EditorRestore(entry);
}

auto Game::EditorRecoverRect() const -> UIRect {
    const float lh = EditorLine(), w = std::min(EditorResX() - 32.0f, lh * 34.0f), h = lh * 15.5f;
    const float x = (EditorResX() - w) * 0.5f, y = std::max(8.0f, (EditorResY() - h) * 0.5f);
    return { x, y, x + w, y + h };
}

auto Game::EditorRecoverButton(int i) const -> UIRect {
    const UIRect p = EditorRecoverRect();
    const float lh = EditorLine(), top = p.T + lh * 6.5f + lh * 2.9f * i;
    return { p.L + 20.0f, top, p.R - 20.0f, top + lh * 2.5f };
}

void Game::EditorRecoverProc(const PointerState& pt) {
    int action = -1;
    for (int i = 0; i < 3; ++i) {
        if (pt.LeftPressed && EditorRecoverButton(i).Contains(pt.X, pt.Y)) { action = i; }
    }
#ifndef __ANDROID__
    Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, [&] { action = 0; });
    Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { action = 2; });
#endif
    if (action < 0) { return; }
    const autosave::Entry entry = std::move(*Editor.Recover);
    Editor.Recover.reset();
    if (action == 0) { EditorRestore(entry); }
    else if (action == 1) { EditorAutoSaveRemove(); EditorMessage("自動保存を消し、譜面のファイルの内容で開きました"); }
    else { EditorClose(); }     // 自動保存は残る (次に開いた時にまた尋ねる)
}

void Game::EditorRecoverDraw(const FontData& sfont) {
    const unsigned int white = gfx::Rgb(255, 255, 255), gray = gfx::Rgb(150, 150, 150);
    const float lh = EditorLine();
    const UIRect p = EditorRecoverRect();
    UIBox({ 0, 0, EditorResX(), EditorResY() }, gfx::Rgb(0, 0, 0), 150);
    UIBox(p, gfx::Rgb(18, 20, 32), 245);
    UIBox(p, gfx::Rgb(255, 200, 40), 255, false);
    const float w = p.R - p.L - 40.0f;
    UIText(sfont, p.L + 20, p.T + lh, FitText("保存していない変更が自動保存に残っています", sfont.Handle, w, false), white);
    UIText(sfont, p.L + 20, p.T + lh * 2.4f, FitText(PathToU8(Editor.Path.filename()), sfont.Handle, w, false), white);
    UIText(sfont, p.L + 20, p.T + lh * 3.8f, FitText("自動保存: " + EditorTimeText(Editor.Recover->SavedAt), sfont.Handle, w, false), gray);
    UIText(sfont, p.L + 20, p.T + lh * 5.2f, FitText("譜面のファイル: " + Editor.RecoverFileTime, sfont.Handle, w, false), gray);
#ifndef __ANDROID__
    const char* labels[] = { "復元する (Enter)", "復元しない (自動保存を消す)", "後で決める (Esc)" };
#else
    const char* labels[] = { "復元する", "復元しない (自動保存を消す)", "後で決める" };
#endif
    for (int i = 0; i < 3; ++i) {
        const UIRect b = EditorRecoverButton(i);
        UIBox(b, i == 0 ? gfx::Rgb(214, 116, 20) : gfx::Rgb(60, 64, 84), 240);
        UIText(sfont, (b.L + b.R) * 0.5f, (b.T + b.B) * 0.5f, FitText(labels[i], sfont.Handle, b.R - b.L - 8, false), white, 1);
    }
}

float Game::EditorBrowseRowHeight() const { return EditorLine() * 2.2f; }

int Game::EditorBrowseRows() const { return std::max(1, (int)((EditorResY() - EditorLine() * 5.0f) / EditorBrowseRowHeight())); }

auto Game::EditorBrowseRow(int row) const -> UIRect {
    const float top = EditorLine() * 2.5f, h = EditorBrowseRowHeight();
    return { 24.0f, top + h * row, EditorResX() - 24.0f, top + h * row + h - 6.0f };
}

void Game::EditorBrowseProc(const PointerState& pt) {
    const int n = (int)Editor.BrowseList.size(), rows = EditorBrowseRows();
    Editor.BrowseTop = std::clamp(Editor.BrowseTop - pt.Wheel * 2, 0, std::max(0, n - rows));
    for (int r = 0; r < rows && Editor.BrowseTop + r < n; ++r) {
        if (pt.LeftPressed && EditorBrowseRow(r).Contains(pt.X, pt.Y)) {
            Editor.Browsing = false;
            Skin.Base->Title.SE.Don.Play();
            const autosave::Entry entry = Editor.BrowseList[Editor.BrowseTop + r];
            EditorRecoverOpen(entry);
            return;
        }
    }
    const UIRect back{ EditorResX() - 200.0f, 8.0f, EditorResX() - 24.0f, EditorLine() * 2.0f };
    if (pt.LeftPressed && back.Contains(pt.X, pt.Y)) { Editor.Browsing = false; }
#ifndef __ANDROID__
    Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { Editor.Browsing = false; });
#endif
}

void Game::EditorBrowseDraw(const FontData& sfont) {
    const unsigned int white = gfx::Rgb(255, 255, 255), gray = gfx::Rgb(150, 150, 150);
    UIText(sfont, 24, EditorLine(), "復元する自動保存を選んでください", white);
    const UIRect back{ EditorResX() - 200.0f, 8.0f, EditorResX() - 24.0f, EditorLine() * 2.0f };
    UIBox(back, gfx::Rgb(60, 64, 84), 230);
    UIText(sfont, (back.L + back.R) * 0.5f, (back.T + back.B) * 0.5f, "戻る", white, 1);
    const int n = (int)Editor.BrowseList.size(), rows = EditorBrowseRows();
    for (int r = 0; r < rows && Editor.BrowseTop + r < n; ++r) {
        const UIRect row = EditorBrowseRow(r);
        const auto& entry = Editor.BrowseList[Editor.BrowseTop + r];
        const fs::path& p = entry.Path;
        UIBox(row, gfx::Rgb(44, 48, 64), 230);
        UIText(sfont, row.L + 12, row.T + (row.B - row.T) * 0.33f, FitText(PathToU8(p.stem()), sfont.Handle, row.R - row.L - 24, false), white);
        UIText(sfont, row.L + 12, row.T + (row.B - row.T) * 0.75f, FitText("自動保存 " + EditorTimeText(entry.SavedAt) + "   " + PathToU8(p.parent_path()), sfont.Handle, row.R - row.L - 24, false), gray);
    }
    UIText(sfont, EditorResX() - 24, EditorResY() - EditorLine(), std::to_string(Editor.BrowseTop + 1) + "-" + std::to_string(std::min(n, Editor.BrowseTop + rows)) + " / " + std::to_string(n), gray, 2);
}

fs::path Game::EditorDefaultFolder() const {
    if (!Editor.Path.empty()) { return Editor.Path.parent_path(); }
    if (!Config.SongDirectories.empty()) { return ResolveSongDirectory(Config.SongDirectories.front()); }
    return GetExecutablePath();
}

bool Game::EditorOpen(const fs::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        EditorMessage("譜面を開けませんでした: " + PathToU8(path.filename()));
        return false;
    }
    std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    if (!EditorLoad(path, std::move(raw))) { return false; }
    EditorAutoSaveCheck();
    return true;
}

bool Game::EditorLoad(const fs::path& path, std::string raw) {
    if (raw.starts_with("\xEF\xBB\xBF")) { raw.erase(0, 3); }
    auto doc = EditorParse(raw);
    if (!doc) { EditorMessage("譜面を読み込めませんでした (osu!taiko は Mode:1 に対応)"); return false; }
    EditorAutoSaveFinish();
    ++Editor.Revision;
    Editor.Doc = std::move(*doc);
    Editor.Recover.reset();
    Editor.CheckTop = 0;
    Editor.CheckSelected = -1;
    crash::Set(crash::Info::Chart, FavoriteKey(path));
    Editor.WasSjis = !raw.empty() && !is_valid_utf8(raw);
    Editor.Path = path;
    if (ToLower(PathToU8(path.extension())) == ".osu") {
        Editor.WasSjis = false;
        Editor.Path += ".tja";
        std::error_code ec;
        for (int suffix = 1; fs::exists(Editor.Path, ec); ++suffix) {
            Editor.Path = path; Editor.Path += "." + std::to_string(suffix) + ".tja";
        }
    }
    Editor.Open = true;
    // #HBSCROLL / #BMSCROLL の譜面はゲームでも次郎形式で遊ぶことが多いので、最初から次郎形式で流す
    Editor.PreviewJiro = (Config.JiroChartMode || std::ranges::any_of(Editor.Doc.Courses, [](const tja::Course& c) {
        return std::ranges::any_of(c.Header, [](const std::string& h) { return tja::StartsWithKey(h, "#HBSCROLL") || tja::StartsWithKey(h, "#BMSCROLL"); });
    })) && tja::Document::GetValue(Editor.Doc.Header, "FASOSUFORMAT").empty();
    Editor.Dirty = false;
    Editor.AutoSaveRevision = Editor.Revision;
    Editor.Undo.clear();
    Editor.Redo.clear();
    Editor.Course = 0;
    // 鬼のコースがあれば最初に開く
    for (int i = 0; i < (int)Editor.Doc.Courses.size(); ++i) {
        if (ToLower(Editor.Doc.CourseName(i)) == "oni" || Editor.Doc.CourseName(i) == "3") { Editor.Course = i; break; }
    }
    Editor.Top = Editor.CursorMeasure = Editor.CursorSlot = 0;
    EditorLoadFolds();      // 前に折りたたんでいた範囲を戻す
    Editor.Panel = EditorState::PanelType::None;
    EditorMessage("開きました: " + PathToU8(path.filename()));
    return true;
}

bool Game::EditorSave() {
    if (!Editor.Open || Editor.Path.empty()) { return false; }
    EditorStoreFolds();
    std::string utf8;
    try { utf8 = Editor.Doc.Write(); }
    catch (const std::exception& e) { EditorMessage(std::string("保存できません: ") + e.what()); return false; }
    std::string bytes;
    bool sjis = false;
#ifndef __ANDROID__
    if (Editor.WasSjis) {
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
        std::wstring wide(wlen, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), wide.data(), wlen);
        BOOL lossy = FALSE;
        const int slen = WideCharToMultiByte(932, WC_NO_BEST_FIT_CHARS, wide.data(), wlen, nullptr, 0, nullptr, &lossy);
        if (!lossy && slen > 0) {
            bytes.resize(slen);
            WideCharToMultiByte(932, WC_NO_BEST_FIT_CHARS, wide.data(), wlen, bytes.data(), slen, nullptr, &lossy);
            sjis = !lossy;
        }
    }
#endif
    if (!sjis) { bytes = "\xEF\xBB\xBF" + utf8; }
    std::error_code ec;
    // 初めて上書きする時は元のファイルを .bak として残す
    if (fs::exists(Editor.Path, ec)) {
        fs::path backup = Editor.Path;
        backup += ".bak";
        if (!fs::exists(backup, ec)) { fs::copy_file(Editor.Path, backup, ec); }
    }
    fs::path temp = Editor.Path;
    temp += ".tmp";
    // 保存したら自動保存を消すので、先にディスクへ確実に書き込む
    if (!safefile::WriteDurable(temp, bytes)) {
        fs::remove(temp, ec);
        EditorMessage("保存できませんでした (書き込みできない場所か、空き容量がありません)");
        return false;
    }
    fs::rename(temp, Editor.Path, ec);
    if (ec) {
        fs::remove(temp, ec);
        EditorMessage("保存できませんでした (ファイルを使用中の可能性があります)");
        return false;
    }
    Editor.Dirty = false;
    EditorAutoSaveRemove();
    Editor.WasSjis = sjis;
    Editor.Rescan = true;
    EditorMessage("保存しました: " + PathToU8(Editor.Path.filename()) + (sjis ? " (Shift_JIS)" : " (UTF-8)"));
    return true;
}

void Game::EditorNewChart(const fs::path& path, const fs::path& audio) {
    if (ToLower(PathToU8(path.extension())) != ".tja") {
        EditorMessage("新規作成は TJA 形式 (*.tja) を指定してください");
        return;
    }
    std::string wave;
    if (!audio.empty()) {
        wave = EditorWaveValue(audio, path.parent_path());
    }
    EditorAutoSaveFinish();
    Editor.Recover.reset();
    Editor.CheckTop = 0;
    Editor.CheckSelected = -1;
    ++Editor.Revision;
    Editor.Doc = tja::Document::NewChart(PathToU8(path.stem()), wave);
    Editor.Path = path;
    crash::Set(crash::Info::Chart, FavoriteKey(path));
    Editor.Open = true;
    Editor.PreviewJiro = Config.JiroChartMode;
    Editor.WasSjis = false;
    Editor.Undo.clear();
    Editor.Redo.clear();
    Editor.Course = 0;
    Editor.Top = Editor.CursorMeasure = Editor.CursorSlot = 0;
    Editor.Folds.clear();
    Editor.OpenFolds.clear();
    if (EditorSave()) { EditorMessage("新しい譜面を作りました: " + PathToU8(path.filename())); }
}

int Game::CourseIndexFromName(std::string name) {
    name = ToLower(std::string(strtrim(name)));
    static const char* names[] = { "easy", "normal", "hard", "oni", "edit", "tower", "dan" };
    for (int i = 0; i < 7; ++i) { if (name == names[i]) { return i; } }
    if (name == "ura") { return 4; }
    int num = -1;
    std::from_chars(name.data(), name.data() + name.size(), num);
    return num >= 0 && num < (int)CourseType::Count ? num : (int)CourseType::Oni;
}

void Game::EditorTestPlay() {
    if (!Editor.Open || Editor.Path.empty()) { return; }
    EditorStopPreview();
    try { Editor.TestText = Editor.Doc.Write(); }
    catch (const std::exception& e) { EditorMessage(std::string("テストプレイできません: ") + e.what()); return; }
    EditorAutoSave(true);
    Editor.TestMeasure = Editor.CursorMeasure;
    Editor.Testing = true;
    Editor.SavedTraining = Config.TrainingMode;
    Editor.SavedAutoPlay = Config.AutoPlay;
    Config.TrainingMode = false;     // 開始位置は編集カーソルで固定し、演奏画面では移動させない
    // 次郎形式は疑似再生の「次郎形式再生」と同じにする (時刻の計算をそろえる。編集画面に戻ると元の設定に戻る)
    if (!Config.JiroChartModeSaved) { Config.JiroChartModeSaved = Config.JiroChartMode; }
    Config.JiroChartMode = EditorJiroPreviewEnabled();
    CourseIndex = (size_t)CourseIndexFromName(Editor.Doc.CourseName(Editor.Course));
    Training.Init();
    PrevScene = Scene::Editor;
    NowScene = Scene::Loading;
}

namespace {
    fs::path EditorFoldsFile() { return GetExecutablePath() / "editorfolds.json"; }
    json ReadEditorFolds() {
        std::ifstream in(EditorFoldsFile());
        json data = in ? json::parse(in, nullptr, false) : json::object();
        return data.is_object() ? data : json::object();
    }
}

void Game::EditorStoreFolds() {
    if (!Editor.Open || Editor.Path.empty() || EditorCourse() == nullptr) { return; }
    try {
        json data = ReadEditorFolds();
        const std::string key = PathToU8(fs::absolute(Editor.Path).lexically_normal()), course = Editor.Doc.CourseName(Editor.Course);
        auto pairs = [](const std::vector<std::pair<int, int>>& list) { json a = json::array(); for (const auto& [f, t] : list) { a.push_back({ f, t }); } return a; };
        if (Editor.Folds.empty() && Editor.OpenFolds.empty()) {
            if (data.contains(key) && data[key].is_object()) { data[key].erase(course); if (data[key].empty()) { data.erase(key); } }
        }
        else { data[key][course] = { { "folds", pairs(Editor.Folds) }, { "open", pairs(Editor.OpenFolds) } }; }
        const std::string text = data.dump(1, ' ', false, json::error_handler_t::replace);     // 書き出せない時に、今あるファイルを空にしない
        std::ofstream out(EditorFoldsFile());
        out << text;
    }
    catch (...) {}      // 保存できなくても編集は続ける
}

void Game::EditorLoadFolds() {
    Editor.Folds.clear();
    Editor.OpenFolds.clear();
    if (!Editor.Open || Editor.Path.empty() || EditorCourse() == nullptr) { return; }
    try {
        const json data = ReadEditorFolds();
        const std::string key = PathToU8(fs::absolute(Editor.Path).lexically_normal()), course = Editor.Doc.CourseName(Editor.Course);
        if (!data.contains(key) || !data[key].is_object() || !data[key].contains(course)) { return; }
        const json& entry = data[key][course];
        auto read = [&](const char* name, std::vector<std::pair<int, int>>& out) {
            if (!entry.contains(name) || !entry[name].is_array()) { return; }
            for (const auto& p : entry[name]) {
                if (p.is_array() && p.size() == 2 && p[0].is_number_integer() && p[1].is_number_integer()) { out.push_back({ p[0].get<int>(), p[1].get<int>() }); }
            }
        };
        read("folds", Editor.Folds);
        read("open", Editor.OpenFolds);
    }
    catch (...) { Editor.Folds.clear(); Editor.OpenFolds.clear(); }
    EditorNormalizeFolds();     // 譜面が外で書き換えられていても、小節の数を超えない・重ならないようにする
}
