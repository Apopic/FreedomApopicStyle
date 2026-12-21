// 設定: 項目の操作 (値の変更・文字の入力・キーの割り当て)
#include "../Game.hpp"

auto Game::ConfigItems() -> std::vector<ConfigItem>& {
    return ConfigUI.Categories[ConfigUI.Category].Items;
}

void Game::ConfigEnsureVisible() {
    const int n = (int)ConfigItems().size();
    const int vis = ConfigVisibleRows();
    ConfigUI.Selected = std::clamp(ConfigUI.Selected, 0, std::max(n - 1, 0));
    if (ConfigUI.Selected < ConfigUI.Scroll) { ConfigUI.Scroll = ConfigUI.Selected; }
    if (ConfigUI.Selected >= ConfigUI.Scroll + vis) { ConfigUI.Scroll = ConfigUI.Selected - vis + 1; }
    ConfigUI.Scroll = std::clamp(ConfigUI.Scroll, 0, std::max(n - vis, 0));
}

void Game::ConfigSetCategory(int index) {
    ConfigUI.TaikoEditing = false;
    const int n = (int)ConfigUI.Categories.size();
    ConfigUI.Category = ((index % n) + n) % n;
    ConfigUI.Selected = 0;
    ConfigUI.Scroll = 0;
    ConfigUI.KeySlot = 0;
}

void Game::ConfigChanged() {
    Config.Write();
}

void Game::ConfigRebuildFoldersIfNeeded() {
    if (!ConfigUI.FoldersDirty) { return; }
    ConfigUI.FoldersDirty = false;
    for (auto& cat : ConfigUI.Categories) {
        if (cat.Name == FolderCategoryName) {
            BuildFolderItems(cat.Items);
        }
    }
    ConfigEnsureVisible();
    ConfigUI.KeySlot = std::clamp(ConfigUI.KeySlot, 0, std::max(ConfigPartCount(ConfigItems()[ConfigUI.Selected]) - 1, 0));
}

void Game::ConfigStep(ConfigItem& item, int dir) {
    if (!item.Step) { return; }
    item.Step(dir);
    Skin.Base->Title.SE.Ka.Play();
    ConfigChanged();
}

void Game::ConfigBeginEdit(ConfigItem& item) {
    if (!item.Set) { return; }
    Skin.Base->Title.SE.Don.Play();
#ifndef __ANDROID__
    if (ConfigUI.Editing) { sys::EndTextInput(ConfigUI.EditHandle); ConfigUI.Editing = false; }
    ConfigUI.EditHandle = sys::BeginTextInput("", (size_t)(1024), false);
    sys::SetTextInputString(ConfigUI.EditHandle, item.Get().c_str());
    ((void)0);
    sys::SetTextInputFont(ConfigSmallFont().Handle);
    ConfigUI.Editing = true;
#else
    if (item.Set(GetInputText(item.Name))) {
        ConfigChanged();
    }
#endif
}

void Game::ConfigEndEdit(bool apply) {
#ifndef __ANDROID__
    if (!ConfigUI.Editing) { return; }
    if (apply) {
        const std::string buf = sys::TextInputString(ConfigUI.EditHandle);
        auto& item = ConfigItems()[ConfigUI.Selected];
        const auto before = ConfigUI.MessageUntil;
        if (item.Set && item.Set(buf)) {
            ConfigChanged();
        }
        else if (item.Set && ConfigUI.MessageUntil == before) {
            ShowConfigMessage("入力した値は使えません (長すぎる・空欄・数値でないなど)");
        }
    }
    sys::EndTextInput(ConfigUI.EditHandle);
    ConfigUI.EditHandle = 0;
    ConfigUI.Editing = false;
#endif
}

#ifndef __ANDROID__
void Game::ConfigAssignKey(ConfigItem& item, int key) {
    if (item.Keys == nullptr || key <= 0 || key >= 256) { return; }
    auto& keys = *item.Keys;
    int slot = std::clamp(ConfigUI.KeySlot, 0, (int)keys.size());
    if (slot < (int)keys.size() && keys[slot] == key) { return; }

    std::string movedfrom;
    for (int lane = 0; lane < _ConfigData::KeyLaneCount; ++lane) {
        auto* other = Config.KeyLanes(lane);
        if (other != item.Keys && std::erase(*other, key) > 0) {
            movedfrom = ConfigLaneName(lane);
        }
    }
    if (auto it = std::ranges::find(keys, key); it != keys.end()) {
        const int from = (int)(it - keys.begin());
        keys.erase(it);
        if (from < slot) { --slot; }
    }
    if (slot < (int)keys.size()) {
        keys[slot] = key;
    }
    else if (keys.size() < _ConfigData::MaxKeysPerLane) {
        keys.push_back(key);
    }
    if (!movedfrom.empty()) {
        const auto names = Config.GetKeyName({ key });
        ShowConfigMessage("「" + (names.empty() ? std::string("?") : names[0]) + "」を" + movedfrom + "から外しました");
    }
    Skin.Base->Title.SE.Don.Play();
    ConfigChanged();
}

void Game::ConfigRemoveKey(ConfigItem& item, int slot) {
    if (item.Keys == nullptr || slot < 0 || slot >= (int)item.Keys->size()) { return; }
    item.Keys->erase(item.Keys->begin() + slot);
    Skin.Base->Title.SE.Ka.Play();
    ConfigChanged();
}

#endif
void Game::ConfigFolderPart(ConfigItem& item, int part) {
    if (item.Type == ConfigItemType::FolderAdd) {
        if (part == 0) { FolderBrowse(-1); }
        else { ConfigBeginEdit(item); }
        return;
    }
    if (part == 1) { FolderRemove(item.Index); }
}

void Game::ConfigActivate(ConfigItem& item) {
    switch (item.Type) {
    case ConfigItemType::Bool:
    case ConfigItemType::Choice:
        ConfigStep(item, 1);
        break;
    case ConfigItemType::Number:
    case ConfigItemType::Text:
        ConfigBeginEdit(item);
        break;
    case ConfigItemType::Key:
        Skin.Base->Title.SE.Don.Play();
        ConfigUI.Capturing = true;
#ifndef __ANDROID__
        std::copy(std::begin(__gotkeyboardinput), std::end(__gotkeyboardinput), ConfigUI.CapturePrev);
#endif
        break;
    case ConfigItemType::Folder:
    case ConfigItemType::FolderAdd:
        ConfigFolderPart(item, ConfigUI.KeySlot);
        break;
    case ConfigItemType::Action:
        if (item.Step) {
            Skin.Base->Title.SE.Don.Play();
            item.Step(1);
        }
        break;
    }
}

#ifndef __ANDROID__
std::vector<int> Game::NewlyPressedKeys(byte (&prev)[256]) {
    std::vector<int> out;
    for (int key = 1; key < 256; ++key) {
        const bool down = __gotkeyboardinput[key] != 0;
        if (down && !prev[key]) { out.push_back(key); }
        prev[key] = down ? 1 : 0;
    }
    return out;
}

#endif
