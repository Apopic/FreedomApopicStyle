// 譜面制作: ボタンの一覧・説明・絵
#include "../Game.hpp"

auto Game::EditorButtons() -> std::vector<EditorButton> {
    std::vector<EditorButton> out;
    EditorGroups.clear();
    if (!Editor.Open) { return out; }
    const float lh = EditorLine();
    const float h = lh * 1.7f;              // ボタンの高さ
    const float pad = 6.0f, gap = 10.0f;
    const float left = 12.0f, right = EditorResX() - 12.0f;
    float x = left, y = 8.0f;
    struct Item { std::string Label; std::function<void()> Action; bool Active = false; EditorIcon Icon = EditorIcon::None; char Note = 0; };
    auto itemwidth = [&](const Item& it) {
        if (it.Icon == EditorIcon::SpeedValue) {
            return h + EditorTextWidth(FormatNumber(Editor.PreviewSpeed, 2) + "x") + 12.0f;
        }
        return it.Icon != EditorIcon::None ? h * (it.Icon == EditorIcon::Note ? 1.15f : 1.0f) : EditorTextWidth(it.Label) + 28.0f;
    };
    // まとまりごとに並べる (入りきらなければ次の段へ)。見出しはまとまりの左に小さく書く
    auto group = [&](const std::string& name, std::vector<Item> items) {
        const float labelw = EditorTextWidth(name) + 12.0f;
        float width = pad + labelw;
        for (const auto& it : items) { width += itemwidth(it) + 4.0f; }
        width += pad - 4.0f;
        if (x > left && x + width > right) { x = left; y += h + pad * 2 + 6.0f; }
        EditorGroups.push_back({ { x, y, x + width, y + h + pad * 2 }, name });
        float bx = x + pad + labelw;
        for (auto& it : items) {
            const float w = itemwidth(it);
            out.push_back({ { bx, y + pad, bx + w, y + pad + h }, it.Label, std::move(it.Action), it.Active, it.Icon, it.Note });
            bx += w + 4.0f;
        }
        x += width + gap;
        EditorButtonsBottom = y + h + pad * 2;
    };
    auto newline = [&] { if (x > left) { x = left; y += h + pad * 2 + 6.0f; } };
    auto panel = [this](EditorState::PanelType type) {
        return [this, type] { Editor.Panel = Editor.Panel == type ? EditorState::PanelType::None : type; };
    };
    group("ファイル", {
        { "保存", [this] { if (EditorSave()) { Skin.Base->Title.SE.Don.Play(); } }, false, EditorIcon::Save },
        { "テストプレイ", [this] { EditorTestPlay(); }, false, EditorIcon::Test },
        { "閉じる", [this] { EditorClose(); }, false, EditorIcon::Close },
    });
    group("再生", {
        { Editor.Preview ? "■ 停止" : "▶ 再生", [this] { EditorTogglePreview(); }, Editor.Preview, Editor.Preview ? EditorIcon::Stop : EditorIcon::Play },
        { "◀ 速度", [this] { EditorSetPreviewSpeed(-1); }, false, EditorIcon::SpeedDown },
        { "速度 " + FormatNumber(Editor.PreviewSpeed, 2) + "x", [this] { EditorBeginEdit("再生速度 (0.25～2.0)",FormatNumber(Editor.PreviewSpeed,2),[this](const std::string& text) { double value=0; const auto result=fast_float::from_chars(text.data(),text.data()+text.size(),value); if(result.ec==std::errc{}&&result.ptr==text.data()+text.size())EditorApplyPreviewSpeed(value); else EditorMessage("数値を入力してください"); }); }, false, EditorIcon::SpeedValue },
        { "速度 ▶", [this] { EditorSetPreviewSpeed(1); }, false, EditorIcon::SpeedUp },
        { "次郎形式再生", [this] { EditorToggleJiroPreview(); }, EditorJiroPreviewEnabled(), EditorIcon::JiroPreview },
        { Editor.PreviewTaiko ? "太鼓音 ON" : "太鼓音 OFF", [this] { Editor.PreviewTaiko = !Editor.PreviewTaiko; }, Editor.PreviewTaiko, EditorIcon::TaikoSound },
    });
    group("編集", {
        { "表示 ◀", [this] { EditorScrollHorizontal(-1); }, false, EditorIcon::Left },
        { "表示 ▶", [this] { EditorScrollHorizontal(1); }, false, EditorIcon::Right },
        { "元に戻す", [this] { EditorUndo(false); }, false, EditorIcon::Undo },
        { "やり直し", [this] { EditorUndo(true); }, false, EditorIcon::Redo },
        { "範囲選択", [this] { Editor.SelectMode = !Editor.SelectMode; if (!Editor.SelectMode) { Editor.Selecting = false; } }, Editor.SelectMode, EditorIcon::Select },
        { "コピー", [this] { EditorCopy(false); }, false, EditorIcon::Copy },
        { "切り取り", [this] { EditorCopy(true); }, false, EditorIcon::Cut },
        { "貼り付け", [this] { EditorPaste(); }, false, EditorIcon::Paste },
        { "命令を消す", [this] { EditorBeginDeleteCommands(); }, false, EditorIcon::CommandDelete },
    });
    group("小節", {
        { "挿入", [this] {
            EditorChange();
            auto& ms = EditorCourse()->Measures;
            ms.insert(ms.begin() + std::min(Editor.CursorMeasure + 1, (int)ms.size()), tja::Measure{});
            EditorRemapFolds(Editor.CursorMeasure + 1, 0, 1);
            ++Editor.CursorMeasure;
            EditorClamp();
        }, false, EditorIcon::Insert },
        { "折りたたむ", [this] { EditorFold(); }, false, EditorIcon::Fold },
        { "登録解除", [this] { EditorRemoveFoldRegistration(Editor.CursorMeasure); }, false, EditorIcon::Unfold },
        { "削除", [this] {
            auto& ms = EditorCourse()->Measures;
            // 範囲を選んでいる時は、範囲にかかる小節をまとめて消す
            int from = Editor.CursorMeasure, to = Editor.CursorMeasure;
            if (Editor.Selecting) { const auto [a, b] = EditorSelection(); from = a.Measure; to = b.Measure; }
            from = std::clamp(from, 0, (int)ms.size() - 1);
            to = std::clamp(to, from, (int)ms.size() - 1);
            if (to - from + 1 >= (int)ms.size()) { EditorMessage("すべての小節は削除できません (1 小節は残してください)"); return; }
            EditorChange();
            ms.erase(ms.begin() + from, ms.begin() + to + 1);
            EditorRemapFolds(from, to - from + 1, 0);
            Editor.Selecting = false;
            Editor.CursorMeasure = from;
            EditorClamp();
            if (to > from) { EditorMessage(std::to_string(to - from + 1) + " 小節を削除しました"); }
        }, false, EditorIcon::Delete },
    });
    group("譜面", {
        { "ヘッダー", panel(EditorState::PanelType::Header), Editor.Panel == EditorState::PanelType::Header, EditorIcon::Header },
        { "命令", panel(EditorState::PanelType::Commands), Editor.Panel == EditorState::PanelType::Commands, EditorIcon::Command },
        { "ギミック", panel(EditorState::PanelType::Gimmick), Editor.Panel == EditorState::PanelType::Gimmick, EditorIcon::Gimmick },
        { "自動推定", [this] { EditorStartEstimate(); }, false, EditorIcon::Estimate },
        { "次郎ずれ補正", [this] { EditorFixJiroDrift(); }, false, EditorIcon::JiroFix },
        { "譜面チェック", [this] { EditorRunCheck(); }, Editor.Panel == EditorState::PanelType::Check, EditorIcon::Check },
    });
    group("音源", {
        { "音源長→小節数", [this] { EditorFitAudioLength(); }, false, EditorIcon::AudioLength },
        { "現在位置をDEMOSTARTに設定", [this] { EditorSetDemoStart(); }, false, EditorIcon::DemoStart },
        { "波形に音符を合わせる", [this] { EditorBeginWaveAlign(); }, false, EditorIcon::WaveAlign },
        { "範囲のBPMを解析", [this] { EditorBeginBpmAnalyze(); }, false, EditorIcon::BpmAnalyze },
    });
    newline();
    group("コース", {
        { "前のコース", [this] { EditorStoreFolds(); Editor.Course = (Editor.Course + (int)Editor.Doc.Courses.size() - 1) % (int)Editor.Doc.Courses.size(); EditorLoadFolds(); EditorClamp(); }, false, EditorIcon::Left },
        { Editor.Doc.CourseName(Editor.Course), [] {} },
        { "次のコース", [this] { EditorStoreFolds(); Editor.Course = (Editor.Course + 1) % (int)Editor.Doc.Courses.size(); EditorLoadFolds(); EditorClamp(); }, false, EditorIcon::Right },
    });
    group("グリッド", {
        { "細かくしない分割", [this] { EditorSetDivision(-1); }, false, EditorIcon::Left },
        { std::to_string(Editor.Division) + " 分割…", panel(EditorState::PanelType::Grid) },
        { "細かい分割", [this] { EditorSetDivision(1); }, false, EditorIcon::Right },
    });
    static const std::pair<char, const char*> palette[] = {
        { '1', "ドン" }, { '2', "カッ" }, { '3', "大ドン" }, { '4', "大カッ" }, { '5', "連打" },
        { '6', "大連打" }, { '7', "風船" }, { '8', "連打終点" }, { '9', "くすだま" },
    };
    std::vector<Item> notes;
    for (const auto& [type, label] : palette) {
        notes.push_back({ std::string(1, type) + " " + label, [this, t = type] { Editor.Palette = t; }, Editor.Palette == type, EditorIcon::Note, type });
    }
    group("音符", std::move(notes));
    return out;
}

std::string Game::EditorButtonHelp(const std::string& label) {
    static const std::pair<const char*, const char*> helps[] = {
        { "現在位置をDEMOSTARTに設定", "現在の小節・グリッドを選曲時の試聴開始位置にする。BPM・拍子・OFFSETを反映 (Ctrl+Zで戻せる)" },
        { "波形に音符を合わせる", "配置済みのドン／カッの数と配色を保ち、近くの波形の打音に合わせる。範囲選択中はその範囲だけ (Ctrl+Zで戻せる)" },
        { "音源長→小節数", "音源の長さ・OFFSET・BPM・拍子から総小節数を調整する。内容のある小節は削除せず、Ctrl+Z で戻せる" },
        { "登録解除", "カーソルの小節を含む折りたたみ登録を解除する。小節・音符・命令は残る (Ctrl+Z で戻せる)" },
        { "範囲選択", "ON の間は、小節を 2 回押して範囲を選ぶ (Shift+クリックと同じ)。選んだ範囲はコピー・切り取りできる" },
        { "コピー", "選んだ範囲の音符・命令をコピーする (Ctrl+C)" },
        { "切り取り", "選んだ範囲の音符・命令を切り取る (Ctrl+X)" },
        { "貼り付け", "カーソルの位置に貼り付ける (Ctrl+V)" },
        { "譜面チェック", "連打の終わり・風船の打数・命令の書き間違い・音源などを全コース調べて一覧にする。クリックでその場所へ移動 (譜面は書き換えない)" },
        { "次郎ずれ補正", "太鼓さん次郎でミリ秒の切り捨てにより譜面がずれる分を、小節の頭と #BPMCHANGE の直後の #DELAY で打ち消す (何度やっても同じ結果)。範囲を選んでいればその範囲、無ければコース全体 (Ctrl+Z で戻せる)" },
        { "命令を消す", "選んだ範囲 (選んでいなければ譜面全体) の命令を、すべて・または種類 (#SCROLL など) を選んでまとめて消す (Ctrl+Z で戻せる)" },
        { "範囲のBPMを解析", "選んだ範囲の小節の頭を音源から 1 小節ずつ求め、譜面が音源から指定の ms 以上ずれる小節に #BPMCHANGE を入れる (範囲の #BPMCHANGE は入れ直す。Ctrl+Z で戻せる)" },
        { "前のコース", "編集するコースを切り替える (コースの追加はヘッダーから)" },
        { "次のコース", "編集するコースを切り替える (コースの追加はヘッダーから)" },
        { "細かくしない分割", "グリッドを「よく使う分割」の 1 つ粗いものにする" },
        { "細かい分割", "グリッドを「よく使う分割」の 1 つ細かいものにする" },
        { "保存", "譜面を保存する (Ctrl+S)。初めて上書きする時は元のファイルを .bak として残す" },
        { "テストプレイ", "カーソルの小節から演奏してみる (F5)。F1 でオートプレイの切り替え、Esc で戻る" },
        { "▶ 再生", "編集画面のまま、カーソルの位置から音源と一緒に流す (Space)" },
        { "■ 停止", "疑似再生を止める (Space)" },
        { "次郎形式再生", "Edit の譜面マップ内で次郎形式の時刻・疑似再生を切り替える" },
        { "速度", "疑似再生の速度 (0.25～2 倍)。左右ボタンで変更、数値表示を押すと直接入力。音の高さは変わらない" },
        { "ヘッダー", "曲名・BPM・音源 (WAVE)・OFFSET・コースなどを編集する" },
        { "命令", "#BPMCHANGE などの命令をカーソルの位置に入れる" },
        { "ギミック", "太鼓さん次郎のギミック (逆走・瞬間移動・疑似停止など) の書き方を計算して入れる" },
        { "挿入", "カーソルの小節の後ろに空の小節を入れる" },
        { "折りたたむ", "範囲を選んでいればその小節を、無ければ音符の無い命令だけの小節が 3 つ以上続く所 (ギミックの帯) を 1 行に折りたたむ。折りたたんだ行はクリックで開く" },
        { "削除", "カーソルの小節を消す。範囲を選んでいる時は範囲の小節をまとめて消す (Ctrl+Z で元に戻せる)" },
        { "自動推定", "音源から BPM・開始オフセット・拍子を推定する" },
        { "元に戻す", "直前の変更を取り消す (Ctrl+Z)" },
        { "やり直し", "取り消した変更をやり直す (Ctrl+Y)" },
        { "閉じる", "編集を終える (Esc)" },
        { "Easy", "編集するコース。◀ ▶ で切り替える (コースの追加はヘッダーから)" },
        { "Normal", "編集するコース。◀ ▶ で切り替える (コースの追加はヘッダーから)" },
        { "Hard", "編集するコース。◀ ▶ で切り替える (コースの追加はヘッダーから)" },
        { "Oni", "編集するコース。◀ ▶ で切り替える (コースの追加はヘッダーから)" },
        { "Edit", "編集するコース。◀ ▶ で切り替える (コースの追加はヘッダーから)" },
        { "分割", "グリッドの分割数 (1 小節あたり)。押すと一覧、◀ ▶ はよく使う分割だけを切り替える" },
        { "1 ", "ドン" }, { "2 ", "カッ" }, { "3 ", "大ドン" }, { "4 ", "大カッ" }, { "5 ", "連打 (8 の連打終点まで)" },
        { "6 ", "大連打 (8 の連打終点まで)" }, { "7 ", "風船 (打数はヘッダーの BALLOON)" }, { "8 ", "連打・風船の終わり" },
        { "9 ", "くすだま (打数はヘッダーの BALLOON)" },
    };
    for (const auto& [key, help] : helps) {
        if (label.starts_with(key) || label.find(key) != std::string::npos && std::string_view(key).size() > 2) { return help; }
    }
    return {};
}

void Game::EditorDrawIcon(const EditorButton& b, unsigned int color) {
    const UIRect& r = b.Rect;
    const int w = (int)std::ceil(r.R - r.L), h = (int)std::ceil(r.B - r.T);
    // 音符 (スキンの画像と番号の文字) はそのまま描く
    if (b.Icon == EditorIcon::Note || w <= 0 || h <= 0 || w > 512 || h > 512) { EditorDrawIconShape(b, color); return; }
    constexpr int Scale = 4;
    // 速度計は針の向きが倍率で変わるので、倍率もキーに入れる (文字は縮小せずに後で描く)
    const uint64_t speed = b.Icon == EditorIcon::SpeedValue ? (uint64_t)std::clamp((int)std::lround(Editor.PreviewSpeed * 100), 0, 0xFFFF) : 0;
    const uint64_t key = ((uint64_t)b.Icon << 48) | (speed << 32) | ((uint64_t)w << 16) | (uint64_t)h;
    auto it = Editor.IconCache.find(key);
    if (it == Editor.IconCache.end()) {
        // 白い図形を 4 倍の大きさで描き、2 倍 → 等倍と半分ずつ縮小する (線形補間で 2×2 の平均になり、縁が滑らかになる)。
        // 描画先は「白・透明」で消しておくと、重ねた結果が白のままアルファだけが付く
        gfx::Texture big = gfx::CreateTexture(w * Scale, h * Scale, true);
        gfx::Texture mid = gfx::CreateTexture(w * 2, h * 2, true);
        gfx::Texture out = gfx::CreateTexture(w, h, true);
        if (!big || !mid || !out) { EditorDrawIconShape(b, color); return; }
        int cl = 0, ct = 0, cr = 0, cb = 0;
        const bool clipped = gfx::GetClip(cl, ct, cr, cb);
        const gfx::Blend blend = gfx::CurrentBlend();
        const int param = gfx::CurrentBlendParam();
        int br = 255, bg = 255, bb = 255;
        gfx::GetBright(br, bg, bb);
        gfx::ResetClip();
        gfx::SetBright(255, 255, 255);
        gfx::SetAddColor(0, 0, 0);
        gfx::SetBlend(gfx::Blend::Alpha, 255);
        gfx::SetTarget(&big);
        gfx::Clear(gfx::Rgb(255, 255, 255), 0);
        EditorButton scaled = b;
        scaled.Rect = { 0.0f, 0.0f, (float)(w * Scale), (float)(h * Scale) };
        EditorDrawIconShape(scaled, gfx::Rgb(255, 255, 255), false);
        gfx::SetTarget(&mid);
        gfx::Clear(gfx::Rgb(255, 255, 255), 0);
        gfx::DrawTexture(big, 0, 0, (float)(w * 2), (float)(h * 2));
        gfx::SetTarget(&out);
        gfx::Clear(gfx::Rgb(255, 255, 255), 0);
        gfx::DrawTexture(mid, 0, 0, (float)w, (float)h);
        gfx::SetTarget(nullptr);
        gfx::SetBright(br, bg, bb);
        gfx::SetBlend(blend, param);
        if (clipped) { gfx::SetClip(cl, ct, cr, cb); }
        it = Editor.IconCache.emplace(key, std::move(out)).first;
    }
    // 白い画像に色を掛けて描く
    int br = 255, bg = 255, bb = 255;
    gfx::GetBright(br, bg, bb);
    const gfx::Blend blend = gfx::CurrentBlend();
    const int param = gfx::CurrentBlendParam();
    gfx::SetBright(gfx::R(color) * br / 255, gfx::G(color) * bg / 255, gfx::B(color) * bb / 255);
    if (blend == gfx::Blend::None) { gfx::SetBlend(gfx::Blend::Alpha, 255); }
    gfx::DrawTexture(it->second, r.L, r.T, r.L + (float)w, r.T + (float)h);
    gfx::SetBlend(blend, param);
    gfx::SetBright(br, bg, bb);
    if (b.Icon == EditorIcon::SpeedValue) {
        UIText(EditorFont(), (r.L + (r.B - r.T) + r.R) * 0.5f, (r.T + r.B) * 0.5f, FormatNumber(Editor.PreviewSpeed, 2) + "x", color, 1);
    }
}

void Game::EditorDrawIconShape(const EditorButton& b, unsigned int color, bool text) {
    const UIRect& r = b.Rect;
    const float cx = (r.L + r.R) * 0.5f, cy = (r.T + r.B) * 0.5f, s = (r.B - r.T) * 0.30f;
    const float t = std::max(2.0f, s * 0.16f);
    auto line = [&](float x0, float y0, float x1, float y1) { gfx::Line(x0, y0, x1, y1, color, t); };
    auto arrowhead = [&](float x, float y, float dx, float dy) {
        // (x, y) を先端に、(dx, dy) の向きの矢じり
        const float len = s * 0.45f, nx = -dy, ny = dx;
        gfx::Triangle(x, y, x - dx * len + nx * len * 0.6f, y - dy * len + ny * len * 0.6f, x - dx * len - nx * len * 0.6f, y - dy * len - ny * len * 0.6f, color, true);
    };
    switch (b.Icon) {
    case EditorIcon::Visible:
    case EditorIcon::Hidden: {
        for (int i = 0; i < 12; ++i) {
            const float x0 = cx - s + 2 * s * i / 12.0f, x1 = cx - s + 2 * s * (i + 1) / 12.0f;
            const float y0 = s * 0.55f * std::sin(3.14159265f * i / 12.0f), y1 = s * 0.55f * std::sin(3.14159265f * (i + 1) / 12.0f);
            line(x0, cy - y0, x1, cy - y1);
            line(x0, cy + y0, x1, cy + y1);
        }
        gfx::Circle(cx, cy, s * 0.25f, 16, color, true);
        if (b.Icon == EditorIcon::Hidden) { line(cx - s * 0.9f, cy + s * 0.9f, cx + s * 0.9f, cy - s * 0.9f); }
        break;
    }
    case EditorIcon::DemoStart:
        line(cx - s * 0.8f, cy - s, cx - s * 0.8f, cy + s);
        gfx::Triangle(cx - s * 0.4f, cy - s * 0.8f, cx - s * 0.4f, cy + s * 0.8f, cx + s * 0.8f, cy, color, true);
        break;
    case EditorIcon::WaveAlign:
        for (int i = -2; i <= 2; ++i) {
            const float x = cx + i * s * 0.4f, height = (i == 0 ? 1.0f : i % 2 ? 0.4f : 0.7f) * s;
            line(x, cy - height, x, cy + height);
        }
        line(cx - s, cy + s, cx - s * 0.25f, cy + s);
        arrowhead(cx - s * 0.25f, cy + s, 1, 0);
        break;
    case EditorIcon::Unfold:    // 開いた小節枠と、登録を外す ×
        gfx::Box(cx - s, cy - s * 0.8f, cx + s * 0.2f, cy + s * 0.8f, color, false, t);
        line(cx - s * 0.6f, cy - s * 0.4f, cx - s * 0.6f, cy + s * 0.4f);
        line(cx + s * 0.35f, cy - s * 0.4f, cx + s, cy + s * 0.4f);
        line(cx + s * 0.35f, cy + s * 0.4f, cx + s, cy - s * 0.4f);
        break;
    case EditorIcon::AudioLength:    // 時計から小節の枠へ
        gfx::Circle(cx - s * 0.35f, cy - s * 0.25f, s * 0.65f, 24, color, false, t);
        line(cx - s * 0.35f, cy - s * 0.7f, cx - s * 0.35f, cy - s * 0.25f);
        line(cx - s * 0.35f, cy - s * 0.25f, cx, cy - s * 0.05f);
        line(cx + s * 0.25f, cy + s * 0.5f, cx + s, cy + s * 0.5f);
        arrowhead(cx + s, cy + s * 0.5f, 1, 0);
        line(cx + s, cy - s * 0.6f, cx + s, cy + s * 0.1f);
        break;
    case EditorIcon::Save:      // フロッピー
        gfx::Box(cx - s, cy - s, cx + s, cy + s, color, false, t);
        gfx::Box(cx - s * 0.55f, cy - s, cx + s * 0.45f, cy - s * 0.35f, color, true);
        gfx::Box(cx - s * 0.6f, cy + s * 0.15f, cx + s * 0.6f, cy + s, color, false, t);
        break;
    case EditorIcon::Test:      // 太鼓 (丸の中のばち)
        gfx::Circle(cx, cy, s, 32, color, false, t);
        gfx::Circle(cx, cy, s * 0.45f, 32, color, true);
        line(cx + s * 0.6f, cy - s * 1.05f, cx + s * 1.1f, cy - s * 0.4f);
        break;
    case EditorIcon::Close:
        line(cx - s * 0.8f, cy - s * 0.8f, cx + s * 0.8f, cy + s * 0.8f);
        line(cx - s * 0.8f, cy + s * 0.8f, cx + s * 0.8f, cy - s * 0.8f);
        break;
    case EditorIcon::Play:
        gfx::Triangle(cx - s * 0.6f, cy - s, cx - s * 0.6f, cy + s, cx + s, cy, color, true);
        break;
    case EditorIcon::SpeedDown:
    case EditorIcon::SpeedUp: {
        // 速度の増減: 二重三角 (早送り / 巻き戻し)。
        const float dir = b.Icon == EditorIcon::SpeedUp ? 1.0f : -1.0f;
        for (int i = -1; i <= 1; i += 2) {
            const float x = cx + i * s * 0.48f;
            gfx::Triangle(x - dir * s * 0.42f, cy - s * 0.65f, x - dir * s * 0.42f, cy + s * 0.65f, x + dir * s * 0.42f, cy, color, true);
        }
        break;
    }
    case EditorIcon::SpeedValue: {
        // 速度計と現在倍率。数値を押して直接入力できる。
        const float h = r.B - r.T;
        const float gx = r.L + h * 0.48f, gy = cy + s * 0.3f;
        const float radius = s * 0.85f;
        float px = gx - radius, py = gy;
        for (int i = 1; i <= 12; ++i) {
            const float a = 3.14159265f * (1.0f - i / 12.0f);
            const float x = gx + std::cos(a) * radius;
            const float y = gy - std::sin(a) * radius;
            line(px, py, x, y);
            px = x; py = y;
        }
        const float a = 3.14159265f * (1.0f - std::clamp((float)(Editor.PreviewSpeed - 0.25) / 1.75f, 0.0f, 1.0f));
        line(gx, gy, gx + std::cos(a) * radius * 0.7f, gy - std::sin(a) * radius * 0.7f);
        gfx::Circle(gx, gy, t * 0.65f, 12, color, true);
        if (text) { UIText(EditorFont(), (r.L + h + r.R) * 0.5f, cy, FormatNumber(Editor.PreviewSpeed, 2) + "x", color, 1); }
        break;
    }
    case EditorIcon::TaikoSound:
        gfx::Box(cx-s, cy-s*.35f, cx-s*.5f, cy+s*.35f, color, true);
        gfx::Triangle(cx-s*.5f, cy-s*.35f, cx+s*.1f, cy-s*.9f, cx+s*.1f, cy+s*.9f, color, true);
        if(b.Active) {line(cx+s*.4f,cy-s*.5f,cx+s*.8f,cy);line(cx+s*.8f,cy,cx+s*.4f,cy+s*.5f);}
        else {line(cx+s*.35f,cy-s*.45f,cx+s,cy+s*.45f);line(cx+s*.35f,cy+s*.45f,cx+s,cy-s*.45f);}
        break;
    case EditorIcon::JiroPreview:
        gfx::Circle(cx, cy, s, 32, color, false, t);
        gfx::Circle(cx, cy, s*.72f, 32, color, false, t);
        line(cx-s*.7f,cy-s*.8f,cx+s*.65f,cy+s*.7f);
        line(cx+s*.7f,cy-s*.8f,cx-s*.65f,cy+s*.7f);
        break;    case EditorIcon::Stop:
        gfx::Box(cx - s * 0.75f, cy - s * 0.75f, cx + s * 0.75f, cy + s * 0.75f, color, true);
        break;
    case EditorIcon::Undo:
    case EditorIcon::Redo: {    // 半円の矢印
        const float dir = b.Icon == EditorIcon::Undo ? 1.0f : -1.0f;
        const int seg = 10;
        float px = 0, py = 0;
        for (int i = 0; i <= seg; ++i) {
            const float a = 3.14159f * (0.15f + 0.85f * i / seg);
            const float x = cx - dir * std::cos(a) * s * 0.8f, y = cy + s * 0.2f - std::sin(a) * s * 0.8f;
            if (i > 0) { line(px, py, x, y); }
            px = x; py = y;
        }
        arrowhead(cx - dir * s * 0.8f - dir * s * 0.05f, cy + s * 0.55f, 0.0f, 1.0f);
        break;
    }
    case EditorIcon::Fold:      // 折りたたみ: 2 本の線を矢印で寄せる
        line(cx - s * 0.8f, cy - s * 0.8f, cx + s * 0.8f, cy - s * 0.8f);
        line(cx - s * 0.8f, cy + s * 0.8f, cx + s * 0.8f, cy + s * 0.8f);
        line(cx, cy - s * 0.6f, cx, cy - s * 0.1f); line(cx - s * 0.3f, cy - s * 0.4f, cx, cy - s * 0.1f); line(cx + s * 0.3f, cy - s * 0.4f, cx, cy - s * 0.1f);
        line(cx, cy + s * 0.6f, cx, cy + s * 0.1f); line(cx - s * 0.3f, cy + s * 0.4f, cx, cy + s * 0.1f); line(cx + s * 0.3f, cy + s * 0.4f, cx, cy + s * 0.1f);
        break;
    case EditorIcon::Insert:
        line(cx - s * 0.8f, cy, cx + s * 0.8f, cy);
        line(cx, cy - s * 0.8f, cx, cy + s * 0.8f);
        break;
    case EditorIcon::Delete:    // ごみ箱
        gfx::Box(cx - s * 0.6f, cy - s * 0.5f, cx + s * 0.6f, cy + s, color, false, t);
        line(cx - s * 0.85f, cy - s * 0.6f, cx + s * 0.85f, cy - s * 0.6f);
        line(cx - s * 0.25f, cy - s * 0.85f, cx + s * 0.25f, cy - s * 0.85f);
        line(cx - s * 0.2f, cy - s * 0.2f, cx - s * 0.2f, cy + s * 0.7f);
        line(cx + s * 0.2f, cy - s * 0.2f, cx + s * 0.2f, cy + s * 0.7f);
        break;
    case EditorIcon::Header:    // 書類
        gfx::Box(cx - s * 0.7f, cy - s, cx + s * 0.7f, cy + s, color, false, t);
        for (int i = 0; i < 3; ++i) { line(cx - s * 0.4f, cy - s * 0.45f + i * s * 0.45f, cx + s * 0.4f, cy - s * 0.45f + i * s * 0.45f); }
        break;
    case EditorIcon::Command:   // #
        line(cx - s * 0.3f, cy - s, cx - s * 0.5f, cy + s);
        line(cx + s * 0.5f, cy - s, cx + s * 0.3f, cy + s);
        line(cx - s * 0.9f, cy - s * 0.35f, cx + s * 0.9f, cy - s * 0.35f);
        line(cx - s * 0.9f, cy + s * 0.35f, cx + s * 0.9f, cy + s * 0.35f);
        break;
    case EditorIcon::Gimmick: { // 星
        float px[10], py[10];
        for (int i = 0; i < 10; ++i) {
            const float a = -3.14159f / 2 + i * 3.14159f / 5, rr = i % 2 == 0 ? s : s * 0.42f;
            px[i] = cx + std::cos(a) * rr; py[i] = cy + std::sin(a) * rr;
        }
        for (int i = 0; i < 10; ++i) { gfx::Triangle(cx, cy, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], color, true); }
        break;
    }
    case EditorIcon::CommandDelete: {    // 命令 (#) と ×
        const float hx = cx - s * 0.3f;
        line(hx - s * 0.2f, cy - s * 0.8f, hx - s * 0.35f, cy + s * 0.8f);
        line(hx + s * 0.3f, cy - s * 0.8f, hx + s * 0.15f, cy + s * 0.8f);
        line(hx - s * 0.65f, cy - s * 0.3f, hx + s * 0.55f, cy - s * 0.3f);
        line(hx - s * 0.75f, cy + s * 0.3f, hx + s * 0.45f, cy + s * 0.3f);
        line(cx + s * 0.35f, cy + s * 0.15f, cx + s * 0.95f, cy + s * 0.85f);
        line(cx + s * 0.95f, cy + s * 0.15f, cx + s * 0.35f, cy + s * 0.85f);
        break;
    }
    case EditorIcon::Check:             // 書類とチェック
        gfx::Box(cx - s * 0.8f, cy - s, cx + s * 0.8f, cy + s, color, false, t);
        line(cx - s * 0.45f, cy + s * 0.05f, cx - s * 0.1f, cy + s * 0.45f);
        line(cx - s * 0.1f, cy + s * 0.45f, cx + s * 0.5f, cy - s * 0.45f);
        break;
    case EditorIcon::JiroFix: {         // 時計と +
        gfx::Circle(cx - s * 0.15f, cy, s * 0.75f, 24, color, false, t);
        line(cx - s * 0.15f, cy, cx - s * 0.15f, cy - s * 0.5f);
        line(cx - s * 0.15f, cy, cx + s * 0.2f, cy);
        line(cx + s * 0.55f, cy + s * 0.65f, cx + s * 1.05f, cy + s * 0.65f);
        line(cx + s * 0.8f, cy + s * 0.4f, cx + s * 0.8f, cy + s * 0.9f);
        break;
    }
    case EditorIcon::BpmAnalyze: {      // メトロノーム
        line(cx - s * 0.75f, cy + s * 0.9f, cx + s * 0.75f, cy + s * 0.9f);
        line(cx - s * 0.75f, cy + s * 0.9f, cx - s * 0.3f, cy - s * 0.9f);
        line(cx + s * 0.75f, cy + s * 0.9f, cx + s * 0.3f, cy - s * 0.9f);
        line(cx - s * 0.3f, cy - s * 0.9f, cx + s * 0.3f, cy - s * 0.9f);
        line(cx, cy + s * 0.55f, cx + s * 0.6f, cy - s * 0.6f);
        gfx::Circle(cx + s * 0.38f, cy - s * 0.18f, t * 0.9f, 12, color, true);
        break;
    }
    case EditorIcon::Estimate: { // 波形
        float px = 0, py = 0;
        for (int i = 0; i <= 16; ++i) {
            const float x = cx - s + 2 * s * i / 16.0f, y = cy - std::sin(i * 3.14159f / 4) * s * (0.3f + 0.7f * (i % 4 == 2));
            if (i > 0) { line(px, py, x, y); }
            px = x; py = y;
        }
        break;
    }
    case EditorIcon::Select:    // 点線の四角
        for (int i = 0; i < 4; ++i) {
            const float a = -s + i * s * 0.5f;
            line(cx + a, cy - s * 0.8f, cx + a + s * 0.3f, cy - s * 0.8f);
            line(cx + a, cy + s * 0.8f, cx + a + s * 0.3f, cy + s * 0.8f);
        }
        line(cx - s, cy - s * 0.8f, cx - s, cy + s * 0.8f);
        line(cx + s, cy - s * 0.8f, cx + s, cy + s * 0.8f);
        break;
    case EditorIcon::Copy:      // 重なった 2 枚
        gfx::Box(cx - s * 0.9f, cy - s * 0.9f, cx + s * 0.3f, cy + s * 0.5f, color, false, t);
        gfx::Box(cx - s * 0.3f, cy - s * 0.4f, cx + s * 0.9f, cy + s, color, false, t);
        break;
    case EditorIcon::Cut:       // はさみ
        gfx::Circle(cx - s * 0.45f, cy + s * 0.55f, s * 0.3f, 16, color, false, t);
        gfx::Circle(cx + s * 0.45f, cy + s * 0.55f, s * 0.3f, 16, color, false, t);
        line(cx - s * 0.3f, cy + s * 0.3f, cx + s * 0.5f, cy - s);
        line(cx + s * 0.3f, cy + s * 0.3f, cx - s * 0.5f, cy - s);
        break;
    case EditorIcon::Paste:     // クリップボード
        gfx::Box(cx - s * 0.75f, cy - s * 0.7f, cx + s * 0.75f, cy + s, color, false, t);
        gfx::Box(cx - s * 0.35f, cy - s, cx + s * 0.35f, cy - s * 0.55f, color, true);
        line(cx - s * 0.4f, cy, cx + s * 0.4f, cy);
        line(cx - s * 0.4f, cy + s * 0.45f, cx + s * 0.4f, cy + s * 0.45f);
        break;
    case EditorIcon::Left:
        gfx::Triangle(cx + s * 0.5f, cy - s * 0.8f, cx + s * 0.5f, cy + s * 0.8f, cx - s * 0.6f, cy, color, true);
        break;
    case EditorIcon::Right:
        gfx::Triangle(cx - s * 0.5f, cy - s * 0.8f, cx - s * 0.5f, cy + s * 0.8f, cx + s * 0.6f, cy, color, true);
        break;
    case EditorIcon::Note: {
        const float lane = (r.B - r.T) * 0.62f;
        if (b.Note == '0') {    // 休符: 消しゴムの印
            line(cx - s * 0.6f, cy - s * 0.6f, cx + s * 0.6f, cy + s * 0.6f);
            line(cx - s * 0.6f, cy + s * 0.6f, cx + s * 0.6f, cy - s * 0.6f);
        }
        else {
            EditorDrawNote(cx, cy, lane, b.Note, 255);
        }
        // 種類の番号 (キーボードの 0～9)
        UIText(EditorFont(), r.L + 4.0f, r.T + EditorFont().Size * 0.45f, std::string(1, b.Note), color);
        break;
    }
    default:
        break;
    }
}
