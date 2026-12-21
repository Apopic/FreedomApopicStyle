// 設定: 描画
#include "../Game.hpp"

void Game::ConfigMenuDraw() {
    if (ConfigUI.Categories.empty()) {
        return;
    }
    auto& font = Skin.Base->ConfigMenu.Font.String;
    auto& sfont = ConfigSmallFont();
    const unsigned int white = gfx::Rgb(255, 255, 255);
    const unsigned int black = gfx::Rgb(0, 0, 0);
    const unsigned int gray = gfx::Rgb(150, 150, 150);
    const unsigned int accent = gfx::Rgb(255, 200, 40);
    const float resx = (float)Skin.Info.Resolution.X;
    const float resy = (float)Skin.Info.Resolution.Y;

    Skin.Base->ConfigMenu.Image.BackGround.Draw({});
    UIText(font, 24, 26, "設定", white);

    // タブ
    for (int i = 0; i < (int)ConfigUI.Categories.size(); ++i) {
        const UIRect r = ConfigTabRect(i);
        const bool active = i == ConfigUI.Category;
        UIBox(r, active ? gfx::Rgb(214, 116, 20) : black, active ? 220 : 140);
        UIBox(r, white, 160, false);
        UIText(sfont, (r.L + r.R) * 0.5f, (r.T + r.B) * 0.5f, FitText(ConfigUI.Categories[i].Name, sfont.Handle, r.R - r.L - 8, false), white, 1);
    }

    // 項目
    auto& items = ConfigItems();
    const UIRect area = ConfigListArea();
    gfx::SetClip((int)area.L, (int)area.T, (int)area.R, (int)area.B);
    const int last = std::min((int)items.size(), ConfigUI.Scroll + ConfigVisibleRows() + 1);
    for (int i = ConfigUI.Scroll; i < last; ++i) {
        auto& item = items[i];
        const float cy = ConfigRowCenter(i);
        const bool selected = i == ConfigUI.Selected;

        const unsigned int add = selected ? 100 : 0;
        gfx::SetAddColor(add, add, add);
        Skin.Base->ConfigMenu.Image.Box.Draw({ 0, cy - Skin.Base->ConfigMenu.Image.Box.Pos.Y });
        gfx::SetAddColor(0, 0, 0);

        float namex = Skin.Base->ConfigMenu.Config.StringPos.X;
        if (namex <= 0) { namex = area.L + 24; }
        UIText(font, namex, cy, FitText(item.Name + (item.Restart ? " *" : ""), font.Handle, ConfigValueRect(i).L - namex - 16.0f, false), white);

        const UIRect v = ConfigValueRect(i);
        switch (item.Type) {
        case ConfigItemType::Bool: {
            const bool on = item.Get() == "ON";
            const UIRect pill{ v.L, v.T, v.L + 140, v.B };
            UIBox(pill, on ? gfx::Rgb(40, 200, 90) : gfx::Rgb(90, 90, 90), 230);
            UIText(sfont, (pill.L + pill.R) * 0.5f, cy, on ? "ON" : "OFF", white, 1);
            break;
        }
        case ConfigItemType::Number:
        case ConfigItemType::Choice: {
            const UIRect l = ConfigArrowRect(i, false);
            const UIRect r = ConfigArrowRect(i, true);
            UIBox(l, black, 150);
            UIBox(r, black, 150);
            UIText(sfont, (l.L + l.R) * 0.5f, cy, "◀", white, 1);
            UIText(sfont, (r.L + r.R) * 0.5f, cy, "▶", white, 1);
            if (!(ConfigUI.Editing && selected)) {
                UIText(sfont, (l.R + r.L) * 0.5f, cy, FitText(item.Get(), sfont.Handle, r.L - l.R - 8, false), white, 1);
            }
            break;
        }
        case ConfigItemType::Text: {
            UIBox(v, black, 150);
            UIBox(v, white, 120, false);
            if (!(ConfigUI.Editing && selected)) {
                const std::string value = item.Get();
                UIText(sfont, v.L + 12, cy, value.empty() ? std::string("(なし)") : FitText(value, sfont.Handle, v.R - v.L - 24, false), value.empty() ? gray : white);
            }
            break;
        }
        case ConfigItemType::Key: {
#ifndef __ANDROID__
            const std::vector<std::string>* names = Config.KeyNameLanes(item.Index);
            const int count = ConfigKeySlotCount(item);
            for (int slot = 0; slot < count; ++slot) {
                const UIRect r = ConfigKeySlotRect(i, slot, count);
                const bool current = selected && slot == ConfigUI.KeySlot;
                const bool addslot = slot >= (int)item.Keys->size();
                UIBox(r, current ? gfx::Rgb(214, 116, 20) : black, current ? 200 : (addslot ? 90 : 150));
                if (addslot) { UIBox(r, white, 110, false); }
                std::string label = addslot ? std::string("+") : (names != nullptr && slot < (int)names->size() ? (*names)[slot] : std::string("?"));
                if (current && ConfigUI.Capturing) { label = "..."; }
                UIText(sfont, (r.L + r.R) * 0.5f, cy, FitText(label, sfont.Handle, r.R - r.L - 8, false), white, 1);
            }
#endif
            break;
        }
        case ConfigItemType::Folder: {
            const UIRect path = ConfigFolderPartRect(i, item.Type, 0);
            const bool exists = item.Index >= 0 && item.Index < (int)ConfigUI.FolderExists.size() && ConfigUI.FolderExists[item.Index];
            UIBox(path, black, 150);
            UIText(sfont, path.L + 12, cy, FitText(item.Get(), sfont.Handle, path.R - path.L - 24, true), exists ? white : gfx::Rgb(255, 120, 120));
            const UIRect del = ConfigFolderPartRect(i, item.Type, 1);
            const bool current = selected && ConfigUI.KeySlot == 1;
            UIBox(del, current ? gfx::Rgb(214, 116, 20) : gfx::Rgb(44, 48, 64), 225);
            UIBox(del, white, 120, false);
            UIText(sfont, (del.L + del.R) * 0.5f, cy, "削除", white, 1);
            break;
        }
        case ConfigItemType::Action: {
            UIBox(v, selected ? gfx::Rgb(214, 116, 20) : gfx::Rgb(44, 48, 64), 225);
            UIBox(v, white, 120, false);
            UIText(sfont, (v.L + v.R) * 0.5f, cy, FitText(item.Get(), sfont.Handle, v.R - v.L - 16, false), white, 1);
            break;
        }
        case ConfigItemType::FolderAdd: {
            for (int part = 0; part < FolderAddParts; ++part) {
                const UIRect r = ConfigFolderPartRect(i, item.Type, part);
                const bool current = selected && ConfigUI.KeySlot == part;
                UIBox(r, current ? gfx::Rgb(214, 116, 20) : gfx::Rgb(44, 48, 64), 225);
                UIBox(r, white, 120, false);
                if (!(ConfigUI.Editing && selected)) {
                    UIText(sfont, (r.L + r.R) * 0.5f, cy, FitText(FolderAddLabel(part), sfont.Handle, r.R - r.L - 12, false), white, 1);
                }
            }
            break;
        }
        }
    }
    gfx::ResetClip();

    // スクロールバー
    const int n = (int)items.size();
    const int vis = ConfigVisibleRows();
    if (n > vis) {
        const float h = area.B - area.T;
        const float top = area.T + h * ConfigUI.Scroll / n;
        const float bottom = area.T + h * std::min(n, ConfigUI.Scroll + vis) / n;
        UIBox({ area.R - 8, area.T, area.R, area.B }, black, 120);
        UIBox({ area.R - 8, top, area.R, bottom }, white, 200);
    }

#ifndef __ANDROID__
    if (ConfigUI.Editing) {
        const UIRect v = ConfigEditRect(ConfigUI.Selected);
        UIBox(v, black, 230);
        UIBox(v, accent, 255, false);
        gfx::SetClip((int)v.L + 4, (int)v.T, (int)v.R - 4, (int)v.B);
        DrawTextInput((int)v.L + 12, (int)(((v.T + v.B) * 0.5f) - font.Size * 0.5f), ConfigUI.EditHandle);
        gfx::ResetClip();
    }
#endif

    // 説明欄 (説明は 2 行まで折り返し、それ以上は省略。操作方法も画面幅で折り返す)
    {
        const float width = resx - 48.0f;
        const float lh = ConfigLineHeight();
        float y = area.B + 12.0f + lh * 0.5f;
        UIBox({ 0, area.B + 4.0f, resx, resy }, black, 110);
        if (!items.empty()) {
            const auto& item = items[ConfigUI.Selected];
            std::vector<std::string> lines = WrapText(item.Help, sfont.Handle, width);
            if (lines.size() > 2) {
                std::string rest;
                for (size_t k = 1; k < lines.size(); ++k) { rest += (k > 1 ? " " : "") + lines[k]; }
                lines.resize(2);
                lines[1] = FitText(rest, sfont.Handle, width, false);
            }
            for (const auto& line : lines) {
                UIText(sfont, 24, y, line, white);
                y += lh;
            }
            y += lh * (2 - (float)lines.size());
            if (std::chrono::steady_clock::now() < ConfigUI.MessageUntil) {
                UIText(sfont, 24, y, FitText(ConfigUI.Message, sfont.Handle, width, false), accent);
            }
            else if (item.Restart) {
                UIText(sfont, 24, y, "* 再起動後に反映されます", accent);
            }
            y += lh;
        }
        else {
            y += lh * 3;
        }
        for (const auto& line : WrapText(ConfigControlsText, sfont.Handle, width)) {
            UIText(sfont, 24, y, line, gray);
            y += lh;
        }
    }

    const UIRect back = ConfigBackRect();
    UIBox(back, black, 180);
    UIBox(back, white, 200, false);
    UIText(sfont, (back.L + back.R) * 0.5f, (back.T + back.B) * 0.5f, "戻る", white, 1);

    if (ConfigUI.RecommendOpen) {
        DrawRecommendPanel(sfont);
    }

    if (ConfigUI.Capturing) {
        UIBox({ 0, 0, resx, resy }, black, 140);
        UIText(sfont, resx * 0.5f, resy * 0.5f, FitText("割り当てるキーかゲームパッドのボタンを押してください (Esc: キャンセル)", sfont.Handle, resx - 48, false), white, 1);
    }
#ifndef __ANDROID__
    if (ConfigUI.Picker) {
        UIBox({ 0, 0, resx, resy }, black, 160);
        UIText(sfont, resx * 0.5f, resy * 0.5f, FitText("エクスプローラーで譜面フォルダを選んでください", sfont.Handle, resx - 48, false), white, 1);
    }
#endif
}
