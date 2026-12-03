#pragma once
#include "../Platform/Text.hpp"

namespace debugtext {
    // Cache individual characters instead of uploading a new image for every
    // changing timestamp/counter. Keep UTF-8 characters intact in device names.
    inline void Draw(int font, float x, float y, std::string_view text, gfx::Color color) {
        const float left = x;
        const float lineHeight = txt::Size(font) * 1.25f;
        for (size_t i = 0; i < text.size();) {
            if (text[i] == '\n') { x = left; y += lineHeight; ++i; continue; }
            if (text[i] == '\r') { ++i; continue; }
            const size_t start = i++;
            while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) { ++i; }
            const auto character = text.substr(start, i - start);
            txt::Draw(font, x, y, character, color);
            x += static_cast<float>(txt::Width(font, character));
        }
    }
}
