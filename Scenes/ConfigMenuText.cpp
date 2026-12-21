// 設定: 文字の折り返し・省略と、文字・箱の描画の部品
#include "../Game.hpp"

std::string Game::FormatNumber(double value, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
    return buf;
}

size_t Game::Utf8CharLen(unsigned char c) {
    return c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
}

std::string Game::TextCacheKey(const std::string& str, int handle, float width, char mode) {
    std::string key;
    key.reserve(str.size() + 16);
    key += mode;
    key.append(reinterpret_cast<const char*>(&handle), sizeof(handle));
    const int w = (int)width;
    key.append(reinterpret_cast<const char*>(&w), sizeof(w));
    key += str;
    return key;
}

std::vector<std::string> Game::WrapText(const std::string& str, int handle, float width) const {
    std::string key = TextCacheKey(str, handle, width, 'w');
    if (auto it = TextWrapCache.find(key); it != TextWrapCache.end()) {
        return it->second;
    }
    if (TextWrapCache.size() > 512) { TextWrapCache.clear(); }

    std::vector<std::string> lines;
    if (handle == -1 || width <= 0) {
        lines.push_back(str);
    }
    else {
        auto fits = [&](const std::string& s) { return (float)GetStrlen(s, handle) <= width; };
        // 折り返してよい位置: 空白・「、。）」・「/」の後。行の 4 割より前なら文字の境目で折る (短すぎる行を作らない)
        auto breakable = [](const std::string& ch) {
            return ch == " " || ch == "/" || ch == ")" || ch == "、" || ch == "。" || ch == "）" || ch == "」" || ch == "・";
        };
        std::string line;
        size_t breakpos = std::string::npos;       // line 内で折り返せる位置 (その文字の直後)
        for (size_t pos = 0; pos < str.size();) {
            const size_t len = std::min(Utf8CharLen((unsigned char)str[pos]), str.size() - pos);
            const std::string ch = str.substr(pos, len);
            pos += len;
            if (ch == "\n") {
                lines.emplace_back(strtrim(line));
                line.clear();
                breakpos = std::string::npos;
                continue;
            }
            if (line.empty() && ch == " ") { continue; }
            if (!line.empty() && !fits(line + ch)) {
                if (breakpos != std::string::npos && breakpos >= line.size() * 2 / 5 && breakpos < line.size()) {
                    std::string rest(strtrim(std::string_view(line).substr(breakpos)));
                    line.resize(breakpos);
                    lines.emplace_back(strtrim(line));
                    line = std::move(rest);
                }
                else {
                    lines.emplace_back(strtrim(line));
                    line.clear();
                }
                breakpos = std::string::npos;
                if (ch == " ") { continue; }
            }
            line += ch;
            if (breakable(ch)) { breakpos = line.size(); }
        }
        if (!line.empty() || lines.empty()) { lines.emplace_back(strtrim(line)); }
    }
    return TextWrapCache.emplace(std::move(key), std::move(lines)).first->second;
}

void Game::DrawFitScreen(FontData& font, Pos2D<float> pos, const std::string& str) const {
    if (font.Handle == -1 || str.empty()) { return; }
    // Song headings keep their right edge inside the screen. Long headings may
    // extend off the left; keep the complete text instead of adding an ellipsis.
    const float screenRight = Skin.Info.Resolution.X - 12.0f - std::max(0.0f, font.Edge);
    const float right = font.Position == FontData::Right ? std::min(pos.X, screenRight) : screenRight;
    const float width = GetStrlenCached(str, font.Handle) * font.WidthScale;
    txt::Draw(font.Handle, right - width, pos.Y - font.Size * .5f, str,
        gfx::Rgb(255, 255, 255), gfx::Rgb(0, 0, 0), font.WidthScale, 1);
}

std::string Game::FitText(const std::string& str, int handle, float width, bool front) const {
    if (handle == -1 || str.empty() || (float)GetStrlenCached(str, handle) <= width) {
        return str;
    }
    std::string key = TextCacheKey(str, handle, width, front ? 'f' : 'e');
    if (auto it = TextFitCache.find(key); it != TextFitCache.end()) {
        return it->second;
    }
    if (TextFitCache.size() > 512) { TextFitCache.clear(); }

    std::vector<size_t> starts;
    for (size_t pos = 0; pos < str.size(); pos += std::min(Utf8CharLen((unsigned char)str[pos]), str.size() - pos)) {
        starts.push_back(pos);
    }
    // 収まる最長の長さを二分探索で求める (幅は文字数に対して単調)
    const std::string ellipsis = "…";
    auto candidate = [&](size_t keep) {
        return front ? ellipsis + str.substr(starts[starts.size() - keep]) : str.substr(0, keep < starts.size() ? starts[keep] : str.size()) + ellipsis;
    };
    size_t lo = 0, hi = starts.size() - 1;
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if ((float)GetStrlen(candidate(mid), handle) <= width) { lo = mid; }
        else { hi = mid - 1; }
    }
    std::string result = lo == 0 ? ellipsis : candidate(lo);
    return TextFitCache.emplace(std::move(key), std::move(result)).first->second;
}

void Game::UIText(const FontData& font, float x, float y, const std::string& str, unsigned int color, int align) {
    if (font.Handle == -1 || str.empty()) { return; }
    const float w = (float)GetStrlenCached(str, font.Handle);
    const float dx = align == 1 ? w * 0.5f : (align == 2 ? w : 0.0f);
    txt::Draw(font.Handle, x - dx, y - font.Size * 0.5f, str.c_str(), color, gfx::Rgb(0, 0, 0));
}

void Game::UIBox(const UIRect& r, unsigned int color, int alpha, bool fill) {
    gfx::SetBlend(gfx::Blend::Alpha, alpha);
    gfx::Box(r.L, r.T, r.R, r.B, color, fill, 2.0f);
    gfx::SetBlend(gfx::Blend::None);
}
