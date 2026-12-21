// 設定: 配置 (行・値・タブなどの位置) とポインターの読み取り
#include "../Game.hpp"

const FontData& Game::ConfigFont() const { return Skin.Base->ConfigMenu.Font.String; }

const FontData& Game::ConfigSmallFont() const {
    const FontData& base = ConfigFont();
    if (base.Handle != ConfigSmallSource || base.Size != ConfigSmallSourceSize) {
        ConfigSmall.Delete();
        ConfigSmallSource = base.Handle;
        ConfigSmallSourceSize = base.Size;
        const float size = std::max(12.0f, std::round((base.Size > 1 ? base.Size : 28.0f) * 0.7f));
        ConfigSmall.Size = size;
        ConfigSmall.Handle = txt::OpenFont({ "", "", size, 3, 1, 0 });
    }
    return ConfigSmall.Handle != -1 ? ConfigSmall : base;
}

float Game::ConfigLineHeight() const {
    const float size = ConfigSmallFont().Size;
    return size > 1 ? size * 1.35f : 24.0f;
}

float Game::ConfigTextWidth(const char* str) const {
    const int handle = ConfigSmallFont().Handle;
    return handle != -1 ? (float)GetStrlenCached(str, handle) : 24.0f * (float)std::strlen(str) / 3.0f;
}

float Game::ConfigFooterHeight() const {
    const size_t controls = WrapText(ConfigControlsText, ConfigSmallFont().Handle, (float)Skin.Info.Resolution.X - 48.0f).size();
    return 12.0f + ConfigLineHeight() * (3.0f + (float)controls);
}

float Game::ConfigRowHeight() const {
    const float d = Skin.Base->ConfigMenu.Config.BoxDistance;
    return d > 8 ? d : 64.0f;
}

auto Game::ConfigListArea() const -> UIRect {
    const float top = 120.0f;
    const float bottom = std::max(top + ConfigRowHeight(), (float)Skin.Info.Resolution.Y - ConfigFooterHeight());
    return { 24.0f, top, (float)Skin.Info.Resolution.X - 24.0f, bottom };
}

int Game::ConfigVisibleRows() const {
    const UIRect area = ConfigListArea();
    return std::max(1, (int)((area.B - area.T) / ConfigRowHeight()));
}

float Game::ConfigRowCenter(int i) const {
    const float h = ConfigRowHeight();
    return ConfigListArea().T + (i - ConfigUI.Scroll) * h + h * 0.5f;
}

auto Game::ConfigRowRect(int i) const -> UIRect {
    const float cy = ConfigRowCenter(i);
    const float h = ConfigRowHeight();
    const UIRect area = ConfigListArea();
    return { area.L, cy - h * 0.5f, area.R, cy + h * 0.5f };
}

float Game::ConfigRowRight() const {
    const auto& box = Skin.Base->ConfigMenu.Image.Box;
    float right = ConfigListArea().R - 24.0f;
    if (box.Size.Width > 0) { right = std::min(right, box.Pos.X + box.Size.Width * 0.5f - 16.0f); }
    return right;
}

float Game::ConfigBoxHeight() const {
    const auto& box = Skin.Base->ConfigMenu.Image.Box;
    return box.Size.Height > 0 ? std::min(ConfigRowHeight(), box.Size.Height) : ConfigRowHeight();
}

auto Game::ConfigValueRect(int i) const -> UIRect {
    const float cy = ConfigRowCenter(i);
    const float h = ConfigBoxHeight() * 0.32f;
    float x = Skin.Base->ConfigMenu.Config.ValPos.X;
    if (x <= 0) { x = Skin.Info.Resolution.X * 0.5f; }
    const float right = ConfigRowRight();
    x = std::min(x, right - 120.0f);
    return { x, cy - h, std::min(x + 420.0f, right), cy + h };
}

auto Game::ConfigArrowRect(int i, bool right) const -> UIRect {
    const UIRect v = ConfigValueRect(i);
    return right ? UIRect{ v.R - 48, v.T, v.R, v.B } : UIRect{ v.L, v.T, v.L + 48, v.B };
}

int Game::ConfigKeySlotCount(const ConfigItem& item) const {
#ifndef __ANDROID__
    if (item.Keys == nullptr) { return 0; }
    const int n = (int)item.Keys->size();
    return n + (n < (int)_ConfigData::MaxKeysPerLane ? 1 : 0);   // 末尾は「+」(追加) の枠
#else
    (void)item;
    return 0;
#endif
}

auto Game::ConfigKeySlotRect(int i, int slot, int count) const -> UIRect {
    const UIRect v = ConfigValueRect(i);
    const float right = ConfigRowRight();
    const float w = std::min(132.0f, (right - v.L) / (float)std::max(count, 1));
    return { v.L + w * slot, v.T, v.L + w * (slot + 1) - 6, v.B };
}

int Game::ConfigPartCount(const ConfigItem& item) const {
    switch (item.Type) {
    case ConfigItemType::Key: return ConfigKeySlotCount(item);
    case ConfigItemType::Folder: return FolderParts;
    case ConfigItemType::FolderAdd: return FolderAddParts;
    default: return 1;
    }
}

auto Game::ConfigFolderPartRect(int i, ConfigItemType type, int part) const -> UIRect {
    const UIRect v = ConfigValueRect(i);
    const float left = v.L;
    const float right = ConfigRowRight();
    if (type == ConfigItemType::FolderAdd) {
        // 2 つのボタンを箱の幅に収まるように並べる
        const float half = (right - left - 8.0f) * 0.5f;
        const float w0 = std::min(ConfigTextWidth(FolderAddLabel(0)) + 40.0f, half);
        const float w1 = std::min(ConfigTextWidth(FolderAddLabel(1)) + 40.0f, right - left - 8.0f - w0);
        if (part == 0) { return { left, v.T, left + w0, v.B }; }
        return { left + w0 + 8.0f, v.T, left + w0 + 8.0f + w1, v.B };
    }
    const float w = ConfigTextWidth("削除") + 32.0f;
    if (part == 1) { return { right - w, v.T, right, v.B }; }
    return { left, v.T, right - w - 8.0f, v.B };   // パス欄
}

auto Game::ConfigEditRect(int i) const -> UIRect {
    if (i < 0 || i >= (int)ConfigUI.Categories[ConfigUI.Category].Items.size()) { return ConfigValueRect(std::max(i, 0)); }
    const ConfigItemType type = ConfigUI.Categories[ConfigUI.Category].Items[i].Type;
    if (type == ConfigItemType::Folder) { return ConfigFolderPartRect(i, type, 0); }
    if (type == ConfigItemType::FolderAdd) {
        const UIRect first = ConfigFolderPartRect(i, type, 0);
        return { first.L, first.T, ConfigRowRight(), first.B };
    }
    return ConfigValueRect(i);
}

auto Game::ConfigTabRect(int i) const -> UIRect {
    const int n = std::max(1, (int)ConfigUI.Categories.size());
    const int handle = ConfigSmallFont().Handle;
    const float avail = Skin.Info.Resolution.X - 48.0f;
    std::vector<float> w(n, avail / n);
    float total = 0;
    for (int k = 0; k < n && k < (int)ConfigUI.Categories.size(); ++k) {
        w[k] = (handle != -1 ? (float)GetStrlenCached(ConfigUI.Categories[k].Name, handle) : 0.0f) + 30.0f;
        total += w[k];
    }
    for (auto& x : w) { x = total < avail ? x + (avail - total) / n : x * avail / total; }
    float l = 24.0f;
    for (int k = 0; k < i && k < n; ++k) { l += w[k]; }
    const float r = l + (i >= 0 && i < n ? w[i] : 0.0f);
    return { l, 52.0f, r - 6.0f, 100.0f };
}

auto Game::ConfigBackRect() const -> UIRect {
    return { (float)Skin.Info.Resolution.X - 184.0f, 6.0f, (float)Skin.Info.Resolution.X - 24.0f, 46.0f };
}

auto Game::ReadPointer() -> PointerState {
    PointerState pt;
    bool right = false, middle = false;
#ifndef __ANDROID__
    sys::MousePos(pt.X, pt.Y);
    // タイトルバーをドラッグしてウィンドウを動かしている間は、クリックとして扱わない
    if (!IsWindowDragging()) {
        const int buttons = sys::MouseButtons();
        pt.Left = (buttons & sys::MouseLeft) != 0;
        right = (buttons & sys::MouseRight) != 0;
        middle = (buttons & sys::MouseMiddle) != 0;
    }
    pt.Wheel = Input::GetInstance().GetMouseWheel();
    if (Script.Mouse && !Script.MouseMessages) {     // 台本どおりに動かしている (System/ScriptTest.cpp)
        pt.X = Script.MouseX;
        pt.Y = Script.MouseY;
        pt.Left = (Script.MouseButtons & sys::MouseLeft) != 0;
        right = (Script.MouseButtons & sys::MouseRight) != 0;
        middle = false;
    }
#else
    // タッチ: 指を離した時に (動かしていなければ) タップ = 左クリック。指を動かすとスクロール (ホイール)、
    // 動かさずに長く押すと右クリック (消す・外す)
    pt.X = PointerPrev.X;
    pt.Y = PointerPrev.Y;
    auto& t = TouchState;
    if (GetTouchInputNum() > 0) {
        GetTouchInput(0, &pt.X, &pt.Y, nullptr, nullptr);
        const auto now = std::chrono::steady_clock::now();
        if (!t.Active) {
            t = TouchTrack{};
            t.Active = true;
            t.StartX = pt.X; t.StartY = pt.Y; t.LastY = pt.Y;
            t.At = now;
        }
        const int slop = std::max(16, Skin.Info.Resolution.Y / 40);
        if (std::abs(pt.X - t.StartX) > slop || std::abs(pt.Y - t.StartY) > slop) { t.Dragged = true; }
        if (t.Dragged && NowScene != Scene::ConfigMenu) {
            const int step = NowScene == Scene::SongSelect || NowScene == Scene::DanSelect
                ? std::max(24, (int)std::lround(std::abs(NowScene == Scene::DanSelect ? Skin.Base->DanSelect.Config.BoxDistance.Y : IsCourseSelect ? Skin.Base->SongSelect.Config.CourseBoxDistance : Skin.Base->SongSelect.Config.BoxDistance.Y)))
                : std::max(24, Skin.Info.Resolution.Y / 18);
            t.Accum += pt.Y - t.LastY;
            t.LastY = pt.Y;
            while (t.Accum >= step) { ++pt.Wheel; t.Accum -= step; }      // 下へ動かす = 上へ戻る
            while (t.Accum <= -step) { --pt.Wheel; t.Accum += step; }
        }
        else if (!t.Long && now - t.At > std::chrono::milliseconds(550)) {
            t.Long = true;
            right = true;
        }
    }
    else if (t.Active) {
        t.Active = false;
        if (!t.Dragged && !t.Long) { pt.Left = true; }
    }
#endif
    pt.LeftPressed = pt.Left && !PointerPrev.Left;
    pt.RightPressed = right && !PointerPrev.Right;
    pt.MiddlePressed = middle && !PointerPrev.Middle;
    pt.Moved = pt.X != PointerPrev.X || pt.Y != PointerPrev.Y;
    PointerPrev.Left = pt.Left;
    PointerPrev.Right = right;
    PointerPrev.Middle = middle;
    PointerPrev.X = pt.X;
    PointerPrev.Y = pt.Y;
    return pt;
}
