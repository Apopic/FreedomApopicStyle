// 設定: 譜面フォルダの項目 (追加・変更・削除・フォルダの選択)
#include "../Game.hpp"

void Game::BuildFolderItems(std::vector<ConfigItem>& items) {
    items.clear();
    ConfigUI.FolderExists.clear();
    const auto& dirs = Config.SongDirectories;
    for (size_t i = 0; i < dirs.size(); ++i) {
        std::error_code ec;
        ConfigUI.FolderExists.push_back(fs::is_directory(ResolveSongDirectory(dirs[i]), ec) ? 1 : 0);
        ConfigItem it;
        it.Name = "SongDirectories[" + std::to_string(i) + "]";
        it.Help = "譜面を探すフォルダ (見つからない時は赤く表示)";
        it.Type = ConfigItemType::Folder;
        it.Index = (int)i;
        it.Get = [this, i] { return i < Config.SongDirectories.size() ? Config.SongDirectories[i] : std::string(); };
        items.push_back(std::move(it));
    }
    ConfigItem add;
    add.Name = "AddSongDirectory";
    add.Help = "譜面フォルダを追加する";
    add.Type = ConfigItemType::FolderAdd;
    add.Get = [] { return std::string(); };
    add.Set = [this](const std::string& str) { return SetSongDirectory(-1, str); };
    items.push_back(std::move(add));
}

bool Game::SameSongDirectory(const std::string& a, const std::string& b) {
    const fs::path pa = ResolveSongDirectory(a), pb = ResolveSongDirectory(b);
    std::error_code ec;
    const bool same = fs::equivalent(pa, pb, ec);
    return ec ? pa == pb : same;
}

bool Game::SetSongDirectory(int index, const std::string& value) {
    std::string dir(strtrim(value));
    // エクスプローラーの「パスのコピー」で付く前後の引用符を外す
    if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') {
        dir = std::string(strtrim(std::string_view(dir).substr(1, dir.size() - 2)));
    }
    if (dir.empty()) {
        ShowConfigMessage("パスが空です");
        return false;
    }
    auto& dirs = Config.SongDirectories;
    if (index >= (int)dirs.size()) {
        return false;
    }
    for (int i = 0; i < (int)dirs.size(); ++i) {
        if (i != index && SameSongDirectory(dirs[i], dir)) {
            ShowConfigMessage("同じフォルダが既に登録されています");
            return false;
        }
    }
    std::error_code ec;
    if (!fs::is_directory(ResolveSongDirectory(dir), ec)) {
        ShowConfigMessage("注意: フォルダが見つかりません (登録はしました)");
    }
    if (index < 0) { dirs.push_back(std::move(dir)); }
    else { dirs[index] = std::move(dir); }
    ConfigUI.FoldersDirty = true;
    return true;
}

void Game::FolderRemove(int index) {
    auto& dirs = Config.SongDirectories;
    if (index < 0 || index >= (int)dirs.size()) { return; }
    if (dirs.size() <= 1) {
        ShowConfigMessage("譜面フォルダは 1 つ以上必要です (参照で別のフォルダに変更できます)");
        return;
    }
    dirs.erase(dirs.begin() + index);
    ConfigUI.FoldersDirty = true;
    Skin.Base->Title.SE.Ka.Play();
    ConfigChanged();
}

#ifndef __ANDROID__
std::wstring Game::PickFolderDialog(HWND owner, const std::wstring& initial) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct ComScope { HRESULT Init; ~ComScope(){if(SUCCEEDED(Init))CoUninitialize();} } com{init};
    std::wstring result;
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        const auto releaseDialog=[](IFileOpenDialog* p){p->Release();};
        std::unique_ptr<IFileOpenDialog,decltype(releaseDialog)> dialogGuard(dialog,releaseDialog);
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        dialog->SetTitle(L"譜面フォルダを選択");   // 譜面フォルダを選択
        if (!initial.empty()) {
            IShellItem* folder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
                dialog->SetFolder(folder);
                folder->Release();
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

#endif
void Game::FolderBrowse(int target) {
#ifndef __ANDROID__
    if (Config.FullScreen) {
        ShowConfigMessage("フルスクリーンではエクスプローラーを開けません。パスを入力してください");
        return;
    }
    if (ConfigUI.Picker) {
        return;
    }
    std::wstring initial;
    {
        const auto& dirs = Config.SongDirectories;
        const fs::path start = target >= 0 && target < (int)dirs.size() ? ResolveSongDirectory(dirs[target]) : GetExecutablePath();
        std::error_code ec;
        if (fs::is_directory(start, ec)) { initial = start.wstring(); }
    }
    auto state = std::make_shared<FolderPickState>();
    ConfigUI.Picker = state;
    ConfigUI.PickerTarget = target;
    const HWND owner = ((HWND)sys::NativeWindow());
    std::thread([state, owner, initial] {
        try { state->Result = PickFolderDialog(owner, initial); }
        catch (...) { state->Result.clear(); }
        state->Done = true;
        }).detach();
    Skin.Base->Title.SE.Don.Play();
#else
    (void)target;
    ShowConfigMessage("パスを入力してください");
#endif
}

void Game::FolderPickFinished(const std::wstring& result, int target) {
    if (result.empty() || target == -2) {
        return;
    }
    const fs::path picked = fs::path(result).lexically_normal();
    // 実行ファイルのフォルダの中なら相対パス、外なら絶対パスで登録する (行のボタンで切り替えられる)
    std::string value = ToRelativeSongDirectory(picked);
    if (const fs::path rel = U8ToPath(value); value.empty() || (!rel.empty() && *rel.begin() == "..")) {
        value = PathToU8(picked);
    }
    if (SetSongDirectory(target, value)) {
        Skin.Base->Title.SE.Don.Play();
        ConfigChanged();
    }
}

const char* Game::FolderAddLabel(int part) {
    static const char* labels[] = { "参照して追加…", "パスを入力…" };
    return part >= 0 && part < FolderAddParts ? labels[part] : "";
}
