// 設定: 画面の開始と終了・毎フレームの操作
#include "../Game.hpp"

void Game::ShowConfigMessage(std::string message, int seconds) {
    ConfigUI.Message = std::move(message);
    ConfigUI.MessageUntil = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
}

void Game::ConfigMenuInit() {
    BuildConfigItems();
    ConfigUI.Category = 0;
    ConfigUI.Selected = 0;
    ConfigUI.Scroll = 0;
    ConfigUI.KeySlot = 0;
    ConfigUI.Editing = false;
    ConfigUI.Capturing = false;
    ConfigUI.FoldersDirty = false;
    ConfigUI.RecommendOpen = false;
    ConfigUI.Recommend.clear();
    ConfigUI.Message.clear();
    ConfigUI.SkinOnEnter = Config.SkinName;
    FinishCalibration();
    ConfigUI.DirsOnEnter = Config.SongDirectories;
    ConfigUI.NameOnEnter = Config.PlayerName;
    ConfigUI.TitleOnEnter = Config.TitleName;
    PointerPrev.Left = true;       // 画面を開いたクリックを項目の操作として扱わない
#ifndef __ANDROID__
    sys::ShowCursor(true);
#endif
}

void Game::PrepareConfigSkin() {
    // 戻る先へ切り替える前に、画像・音声・フォントをすべて確定する。
    Skin.Init(Skin.Root);
    if (std::ranges::find(Skin.Infos,Config.SkinName,&_Skin::SkinInfo::Name)==Skin.Infos.end()) { Config.SkinName="Default"; }
    if (Config.SkinName==ConfigUI.SkinOnEnter && Skin.Info.Name==Config.SkinName) { return; }
    gfx::Clear(); txt::Draw(txt::DefaultFont(), (float)(24), (float)(24), "スキンを読み込んでいます...", gfx::Rgb(255, 255, 255)); gfx::Present();
    Skin.Load(Config.SkinName, Config);
    ((void)0);
    FinishSkinReload();
    ConfigUI.SkinOnEnter=Config.SkinName;
    Config.Write();
#ifndef __ANDROID__
    RawKeyboard::GetInstance().Drain(KeyEvents); KeyEvents.clear();
    Input::GetInstance().ResyncKeys();
#endif
    PointerPrev.Left=PointerPrev.Right=PointerPrev.Middle=true;
    // 読み込み前の説明欄や別解像度の画面を、戻る先の初回描画に残さない。
    gfx::Clear();
}

void Game::ConfigMenuEnd() {
    ConfigEndEdit(false);
    ConfigUI.Capturing = false;
#ifndef __ANDROID__
    // 開いたままのフォルダ選択ダイアログの結果は捨てる (ダイアログを閉じるまで次の選択は開かない)
    if (ConfigUI.Picker) { ConfigUI.PickerTarget = PickerDiscard; }
#endif
    PrepareConfigSkin();
    Config.Write();
    if (Config.SongDirectories != ConfigUI.DirsOnEnter) {
        ReloadCharts();
    }
    if (IsMulti && Config.PlayerName != ConfigUI.NameOnEnter) {
        Online.Net.Send(fasnet::Msg::SetName, fasnet::Text{ Config.PlayerName });
    }
#ifndef __ANDROID__
    DiscordRpc::GetInstance().Start(DiscordAppId());
#endif
    if (IsMulti && Config.TitleName != ConfigUI.TitleOnEnter) {
        Online.Net.Send(fasnet::Msg::SetTitle, fasnet::Text{ Config.TitleName });
    }
#ifndef __ANDROID__
    sys::ShowCursor(!Config.FullScreen);
#endif
    ConfigUI.Categories.clear();
}

void Game::ConfigMenuProc() {
    if (ConfigUI.Categories.empty()) {
        ConfigMenuInit();
    }
    ConfigRebuildFoldersIfNeeded();
    auto Leave = [&] {
        Skin.Base->Title.SE.Don.Play();
        PrepareConfigSkin();
        NowScene = PrevScene;
    };

#ifndef __ANDROID__
    // ---- フォルダ選択ダイアログを開いている間は操作を受け付けない ----
    if (ConfigUI.Picker) {
        if (ConfigUI.Picker->Done) {
            const std::shared_ptr<FolderPickState> state = std::move(ConfigUI.Picker);
            ConfigUI.Picker.reset();
            FolderPickFinished(state->Result, ConfigUI.PickerTarget);
            PointerPrev.Left = PointerPrev.Right = PointerPrev.Middle = true;
            Input::GetInstance().ResyncKeys();
        }
        return;
    }
#endif

    const PointerState pt = ReadPointer();

    if (ConfigUI.RecommendOpen) {
        ConfigRecommendProc(pt);
        return;
    }

#ifndef __ANDROID__
    // ---- 文字入力中 ----
    if (ConfigUI.Editing) {
        const int state = sys::TextInputState(ConfigUI.EditHandle);
        const bool clickout = pt.LeftPressed && !ConfigEditRect(ConfigUI.Selected).Contains(pt.X, pt.Y);
        if (state != 0 || clickout) {
            ConfigEndEdit(state == 1 || clickout);
            Input::GetInstance().ResyncKeys();
        }
        return;
    }
    // ---- キー割り当ての入力待ち ----
    if (ConfigUI.Capturing) {
        // Raw Input のイベントと、ウィンドウが受け取ったキー状態の両方で検出する
        // (Raw Input が届かない環境でも入力待ちから抜けられるように)
        int key = 0;
        for (const auto& e : KeyEvents) {
            if (e.Down) { key = e.VKey; break; }
        }
        if (key == 0) {
            const auto pressed = NewlyPressedKeys(ConfigUI.CapturePrev);
            if (!pressed.empty()) { key = pressed.front(); }
        }
        else {
            NewlyPressedKeys(ConfigUI.CapturePrev);
        }
        // 修飾キーの左右は区別して割り当てる (WndProc では VK_SHIFT などにまとまるため)
        if (key == VK_SHIFT || key == VK_CONTROL || key == VK_MENU) {
            const int lr[3][2] = { { VK_LSHIFT, VK_RSHIFT }, { VK_LCONTROL, VK_RCONTROL }, { VK_LMENU, VK_RMENU } };
            const int idx = key == VK_SHIFT ? 0 : key == VK_CONTROL ? 1 : 2;
            key = (GetAsyncKeyState(lr[idx][1]) & 0x8000) ? lr[idx][1] : lr[idx][0];
        }
        if (key == VK_ESCAPE) {
            ConfigUI.Capturing = false;
        }
        else if (key != 0) {
            ConfigAssignKey(ConfigItems()[ConfigUI.Selected], key);
            ConfigUI.Capturing = false;
        }
        if (!ConfigUI.Capturing) {
            Input::GetInstance().ResyncKeys();
        }
        return;
    }
#endif

    auto& items = ConfigItems();
#ifndef __ANDROID__
    const bool shift = (__gotkeyboardinput[VK_SHIFT] & 1) != 0;
#else
    const bool shift = false;
#endif

    // ---- マウス ----
    for (int i = 0; i < (int)ConfigUI.Categories.size(); ++i) {
        if (pt.LeftPressed && ConfigTabRect(i).Contains(pt.X, pt.Y) && i != ConfigUI.Category) {
            Skin.Base->Title.SE.Ka.Play();
            ConfigSetCategory(i);
            return;
        }
    }
    if (pt.LeftPressed && ConfigBackRect().Contains(pt.X, pt.Y)) {
        Leave();
        return;
    }

    const UIRect area = ConfigListArea();
    int hovered = -1;
#ifndef __ANDROID__
    // Android はタッチ太鼓で操作する (項目のタップは使わない。タブと戻るだけタップ)
    if (area.Contains(pt.X, pt.Y)) {
        const int last = std::min((int)items.size(), ConfigUI.Scroll + ConfigVisibleRows());
        for (int i = ConfigUI.Scroll; i < last; ++i) {
            if (ConfigRowRect(i).Contains(pt.X, pt.Y)) { hovered = i; break; }
        }
    }
    if (hovered >= 0 && (pt.Moved || pt.LeftPressed || pt.RightPressed) && hovered != ConfigUI.Selected) {
        ConfigUI.Selected = hovered;
        ConfigUI.KeySlot = 0;
    }
    if (hovered >= 0 && pt.LeftPressed) {
        auto& item = items[hovered];
        switch (item.Type) {
        case ConfigItemType::Bool:
            ConfigStep(item, 1);
            break;
        case ConfigItemType::Number:
        case ConfigItemType::Choice:
            if (ConfigArrowRect(hovered, false).Contains(pt.X, pt.Y)) {
                ConfigStep(item, shift ? -10 : -1);
            }
            else if (ConfigArrowRect(hovered, true).Contains(pt.X, pt.Y)) {
                ConfigStep(item, shift ? 10 : 1);
            }
            else if (ConfigValueRect(hovered).Contains(pt.X, pt.Y)) {
                ConfigActivate(item);
            }
            break;
        case ConfigItemType::Text:
            ConfigBeginEdit(item);
            break;
        case ConfigItemType::Key: {
            const int count = ConfigKeySlotCount(item);
            for (int slot = 0; slot < count; ++slot) {
                if (ConfigKeySlotRect(hovered, slot, count).Contains(pt.X, pt.Y)) {
                    ConfigUI.KeySlot = slot;
                    ConfigActivate(item);
                    break;
                }
            }
            break;
        }
        case ConfigItemType::Action:
            if (ConfigValueRect(hovered).Contains(pt.X, pt.Y)) {
                ConfigActivate(item);
            }
            break;
        case ConfigItemType::Folder:
        case ConfigItemType::FolderAdd:
            for (int part = 0; part < ConfigPartCount(item); ++part) {
                if (ConfigFolderPartRect(hovered, item.Type, part).Contains(pt.X, pt.Y)) {
                    ConfigUI.KeySlot = part;
                    ConfigFolderPart(item, part);
                    break;
                }
            }
            break;
        }
        return;     // 行の数が変わることがあるので、このフレームの処理はここまで
    }
    if (hovered >= 0 && pt.RightPressed && items[hovered].Type != ConfigItemType::Key && items[hovered].Reset) {
        ConfigResetItem(items[hovered]);
        return;
    }
    if (hovered >= 0 && pt.RightPressed && items[hovered].Type == ConfigItemType::Key) {
        const int count = ConfigKeySlotCount(items[hovered]);
        for (int slot = 0; slot < count; ++slot) {
            if (ConfigKeySlotRect(hovered, slot, count).Contains(pt.X, pt.Y)) {
                ConfigRemoveKey(items[hovered], slot);
                break;
            }
        }
        return;
    }
#else
    (void)area; (void)shift;
#endif
    if (pt.Wheel != 0) {
        // ホイールは一覧のスクロールだけ (値は変えない)
        const int n = (int)items.size();
        ConfigUI.Scroll = std::clamp(ConfigUI.Scroll - pt.Wheel, 0, std::max(n - ConfigVisibleRows(), 0));
        ConfigUI.Selected = std::clamp(ConfigUI.Selected, ConfigUI.Scroll, std::max(ConfigUI.Scroll, std::min(n - 1, ConfigUI.Scroll + ConfigVisibleRows() - 1)));
    }

    // ---- キーボード ----
    auto Move = [&](int dir) {
        if (items.empty()) { return; }
        Skin.Base->Title.SE.Ka.Play();
        ConfigUI.Selected = std::clamp(ConfigUI.Selected + dir, 0, (int)items.size() - 1);
        ConfigUI.KeySlot = 0;
            ConfigEnsureVisible();
    };
    auto Change = [&](int dir) {
        if (items.empty()) { return; }
        auto& item = items[ConfigUI.Selected];
        switch (item.Type) {
        case ConfigItemType::Key:
        case ConfigItemType::Folder:
        case ConfigItemType::FolderAdd:
            Skin.Base->Title.SE.Ka.Play();
            ConfigUI.KeySlot = std::clamp(ConfigUI.KeySlot + dir, 0, std::max(ConfigPartCount(item) - 1, 0));
            break;
        case ConfigItemType::Text:
        case ConfigItemType::Action:
        case ConfigItemType::Bool:
            break;
        default:
            ConfigStep(item, dir * (shift ? 10 : 1));
            break;
        }
    };
    auto Activate = [&] {
        if (!items.empty()) { ConfigActivate(items[ConfigUI.Selected]); }
    };

#ifndef __ANDROID__
    Input::GetInstance().HitKeyProcess(VK_UP, KeyState::Down, [&] { Move(-1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_DOWN, KeyState::Down, [&] { Move(1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyesProcess(Config.KaInputLeft, KeyState::Down, [&] { Move(-1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyesProcess(Config.KaInputRight, KeyState::Down, [&] { Move(1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_LEFT, KeyState::Down, [&] { Change(-1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_RIGHT, KeyState::Down, [&] { Change(1); }, Config.KeyHoldProcInterval);
    Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, Activate);
    Input::GetInstance().HitKeyesProcess(Config.DonInputLeft, KeyState::Down, Activate);
    Input::GetInstance().HitKeyesProcess(Config.DonInputRight, KeyState::Down, Activate);
    Input::GetInstance().HitKeyProcess(VK_TAB, KeyState::Down, [&] {
        Skin.Base->Title.SE.Ka.Play();
        ConfigSetCategory(ConfigUI.Category + (shift ? -1 : 1));
        });
    auto ClearKey = [&] {
        if (items.empty()) { return; }
        auto& item = items[ConfigUI.Selected];
        if (item.Type == ConfigItemType::Key) {
            ConfigRemoveKey(item, ConfigUI.KeySlot);
            ConfigUI.KeySlot = std::clamp(ConfigUI.KeySlot, 0, std::max(ConfigKeySlotCount(item) - 1, 0));
        }
        else if (item.Type == ConfigItemType::Folder) {
            FolderRemove(item.Index);
        }
        else { ConfigResetItem(item); }
    };
    Input::GetInstance().HitKeyProcess(VK_DELETE, KeyState::Down, ClearKey);
    Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, Leave);
#else
    // 面で編集を開始・終了し、縁で移動または値を変更する。
    auto TaikoMove = [&](int dir) {
        const int n = (int)items.size();
        if (n == 0 || (dir < 0 && ConfigUI.Selected == 0) || (dir > 0 && ConfigUI.Selected >= n - 1)) {
            Skin.Base->Title.SE.Ka.Play();
            ConfigSetCategory(ConfigUI.Category + dir);
            if (dir < 0) { ConfigUI.Selected = std::max(0, (int)ConfigItems().size() - 1); ConfigEnsureVisible(); }
            return;
        }
        Move(dir);
    };
    auto TaikoDon = [&] {
        if (items.empty()) { return; }
        auto& item = items[ConfigUI.Selected];
        switch (item.Type) {
        case ConfigItemType::Number:
        case ConfigItemType::Choice:
            ConfigUI.TaikoEditing = !ConfigUI.TaikoEditing;
            Skin.Base->Title.SE.Don.Play();
            break;
        case ConfigItemType::Bool:
            ConfigUI.TaikoEditing = false;
            Activate();
            break;
        case ConfigItemType::Folder:
        case ConfigItemType::FolderAdd:
            if (!ConfigUI.TaikoEditing) { ConfigUI.TaikoEditing = true; }
            else { ConfigFolderPart(item, ConfigUI.KeySlot); ConfigUI.TaikoEditing = false; }
            break;
        default:
            Activate();
            break;
        }
    };
    auto topButton = [&](float x, float y) {
        if (ConfigBackRect().Contains(x, y)) { return true; }
        for (int i = 0; i < (int)ConfigUI.Categories.size(); ++i) {
            if (ConfigTabRect(i).Contains(x, y)) { return true; }
        }
        return false;
    };
    Touch.ProcessTaiko(TouchType::LeftKa, [&] { if (ConfigUI.TaikoEditing) { Change(-1); } else { TaikoMove(-1); } }, topButton);
    Touch.ProcessTaiko(TouchType::RightKa, [&] { if (ConfigUI.TaikoEditing) { Change(1); } else { TaikoMove(1); } }, topButton);
    Touch.ProcessTaiko(TouchType::Don, TaikoDon, topButton);
#endif
}
