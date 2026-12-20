// 文字の描画 (Android: stb_truetype)。Windows の DirectWrite 版 (Platform/Win/Text.cpp) と同じ寸法の決め方:
// フォントの大きさは em の大きさ、上端・下端はフォントの値、文字列は 2 倍の解像度で描いたテクスチャを使い回す。
// 縁取りは文字の形を広げた別のテクスチャにして、縁 → 文字の順に重ねる。
#include "../Text.hpp"
#include "AndroidInternal.hpp"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

namespace txt {
    namespace {
        constexpr float RasterScale = 2.0f;
        constexpr size_t MaxEntries = 768;
        constexpr size_t MaxBytes = 96u << 20;
        constexpr size_t MaxWidths = 8192;

        // フォントファイル (同じファイルは 1 度だけ読む)
        struct FontFile {
            std::vector<unsigned char> Data;
            stbtt_fontinfo Info{};
            bool Ok = false;
        };
        std::map<std::string, std::shared_ptr<FontFile>> Files;
        std::shared_ptr<FontFile> LoadFile(const std::string& path, int index = 0) {
            const std::string key = path + "#" + std::to_string(index);
            if (auto it = Files.find(key); it != Files.end()) { return it->second; }
            auto f = std::make_shared<FontFile>();
            std::ifstream in(path, std::ios::binary);
            if (in) {
                f->Data.assign(std::istreambuf_iterator<char>(in), {});
                const int offset = stbtt_GetFontOffsetForIndex(f->Data.data(), index);
                f->Ok = offset >= 0 && stbtt_InitFont(&f->Info, f->Data.data(), offset) != 0;
                if (!f->Ok) { std::vector<unsigned char>().swap(f->Data); }
            }
            Files[key] = f;
            return f;
        }
        std::vector<std::string> Registered;        // スキンのフォント
        // 日本語の入ったフォントを、使いたい順に並べたもの。
        // 新しい Android の NotoSansCJK は CFF2 (可変フォント) で stb_truetype では読めないので、スキンのフォントでも補う
        std::vector<std::shared_ptr<FontFile>> Fallbacks;
        const std::vector<std::shared_ptr<FontFile>>& FallbackFonts() {
            if (!Fallbacks.empty()) { return Fallbacks; }
            auto add = [](const std::string& path) {
                auto f = LoadFile(path, 0);
                if (f->Ok && stbtt_FindGlyphIndex(&f->Info, 0x3042) != 0) { Fallbacks.push_back(f); }       // 「あ」がある
            };
            for (const char* path : { "/system/fonts/NotoSansCJK-Regular.ttc", "/system/fonts/NotoSansJP-Regular.otf",
                    "/system/fonts/DroidSansJapanese.ttf", "/system/fonts/DroidSansFallback.ttf" }) {
                add(path);
                if (!Fallbacks.empty()) { break; }
            }
            if (Fallbacks.empty()) {
                for (const auto& path : Registered) { add(path); }
                add("/system/fonts/NotoSerifCJK-Regular.ttc");      // スキンのフォントに無い漢字
            }
            if (auto f = LoadFile("/system/fonts/Roboto-Regular.ttf", 0); f->Ok) { Fallbacks.push_back(f); }
            if (Fallbacks.empty()) { Fallbacks.push_back(std::make_shared<FontFile>()); }
            return Fallbacks;
        }
        std::shared_ptr<FontFile> SystemFont() { return FallbackFonts().front(); }
        // フォントの名前 (ファミリー名) が name のファイルを登録されたものから探す
        std::shared_ptr<FontFile> FindByName(const std::string& name) {
            for (const auto& path : Registered) {
                auto f = LoadFile(path, 0);
                if (!f->Ok) { continue; }
                int length = 0;
                // 名前は UTF-16BE (Windows の名前, 英語 / 日本語)。ASCII の名前だけ比べる
                for (int lang : { 0x409, 0x411 }) {
                    const char* n = stbtt_GetFontNameString(&f->Info, &length, STBTT_PLATFORM_ID_MICROSOFT, STBTT_MS_EID_UNICODE_BMP, lang, 1);
                    if (!n || length <= 0) { continue; }
                    std::string ascii;
                    for (int i = 1; i < length; i += 2) { ascii += n[i]; }
                    if (ascii == name) { return f; }
                }
            }
            return nullptr;
        }

        struct FontEntry {
            bool Used = false;
            std::shared_ptr<FontFile> File;
            float Size = 16;
            int Edge = 0;
            bool Bold = false;
            float Ascent = 0, Descent = 0, LineGap = 0;     // 1 倍の大きさ (px)
            float OffsetY = 0;
            float Scale = 0;        // 2 倍の解像度で描く時の、フォントの単位 → px
        };
        std::vector<FontEntry> Fonts;
        int Default = -1;

        struct TextEntry {
            gfx::Texture Fill, Outline;
            float Pad = 0;
            size_t Bytes = 0;
            std::list<std::string>::iterator Use;
        };
        std::unordered_map<std::string, TextEntry> Entries;
        std::list<std::string> UseOrder;        // 先頭ほど最近使った
        size_t TotalBytes = 0;
        std::unordered_map<std::string, int> Widths;
        std::string Key(int handle, std::string_view text) { return std::to_string(handle) + '\x1f' + std::string(text); }

        // UTF-8 → コードポイント
        std::vector<int> Decode(std::string_view s) {
            std::vector<int> out;
            for (size_t i = 0; i < s.size();) {
                const unsigned char c = (unsigned char)s[i];
                int cp = '?', n = 1;
                if (c < 0x80) { cp = c; }
                else if ((c >> 5) == 6 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); n = 2; }
                else if ((c >> 4) == 14 && i + 2 < s.size()) { cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); n = 3; }
                else if ((c >> 3) == 30 && i + 3 < s.size()) { cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F); n = 4; }
                out.push_back(cp);
                i += n;
            }
            return out;
        }
        // その文字を持つフォント (無ければ日本語のフォントから探す)
        const FontFile* FontFor(const FontEntry& f, int cp) {
            if (f.File && f.File->Ok && stbtt_FindGlyphIndex(&f.File->Info, cp) != 0) { return f.File.get(); }
            for (const auto& file : FallbackFonts()) {
                if (file->Ok && stbtt_FindGlyphIndex(&file->Info, cp) != 0) { return file.get(); }
            }
            return f.File && f.File->Ok ? f.File.get() : nullptr;
        }
        float ScaleOf(const FontFile* file, float px) { return stbtt_ScaleForMappingEmToPixels(&file->Info, px); }

        // 1 行の幅 (1 倍の px)
        float Measure(const FontEntry& f, const std::vector<int>& cps) {
            float w = 0;
            for (size_t i = 0; i < cps.size(); ++i) {
                const FontFile* file = FontFor(f, cps[i]);
                if (!file) { continue; }
                const float s = ScaleOf(file, f.Size);
                int advance = 0, lsb = 0;
                stbtt_GetCodepointHMetrics(&file->Info, cps[i], &advance, &lsb);
                w += advance * s;
                if (i + 1 < cps.size() && FontFor(f, cps[i + 1]) == file) { w += stbtt_GetCodepointKernAdvance(&file->Info, cps[i], cps[i + 1]) * s; }
            }
            return w;
        }
        // 形 (アルファ) を半径 r だけ広げる (縁取り・太字)
        std::vector<uint8_t> Dilate(const std::vector<uint8_t>& src, int w, int h, float r) {
            if (r <= 0) { return src; }
            const int ri = (int)std::ceil(r);
            std::vector<uint8_t> out(src.size(), 0);
            std::vector<std::pair<int, int>> offsets;
            for (int dy = -ri; dy <= ri; ++dy) {
                for (int dx = -ri; dx <= ri; ++dx) { if (dx * dx + dy * dy <= r * r + 0.5f) { offsets.push_back({ dx, dy }); } }
            }
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    uint8_t m = 0;
                    for (const auto& [dx, dy] : offsets) {
                        const int sx = x + dx, sy = y + dy;
                        if (sx < 0 || sy < 0 || sx >= w || sy >= h) { continue; }
                        m = std::max(m, src[(size_t)sy * w + sx]);
                        if (m == 255) { break; }
                    }
                    out[(size_t)y * w + x] = m;
                }
            }
            return out;
        }
        gfx::Texture MaskTexture(const std::vector<uint8_t>& mask, int w, int h) {
            std::vector<uint32_t> px(mask.size());
            for (size_t i = 0; i < mask.size(); ++i) { px[i] = ((uint32_t)mask[i] << 24) | 0x00FFFFFFu; }
            gfx::Texture t = gfx::CreateTexture(w, h, false);
            if (t) { gfx::UpdateTexture(t, px.data(), w * 4); }
            return t;
        }
        void Trim() {
            while ((Entries.size() > MaxEntries || TotalBytes > MaxBytes) && !UseOrder.empty()) {
                const std::string key = UseOrder.back();
                UseOrder.pop_back();
                if (auto it = Entries.find(key); it != Entries.end()) { TotalBytes -= it->second.Bytes; Entries.erase(it); }
            }
        }
        TextEntry* GetText(int handle, std::string_view text) {
            const std::string key = Key(handle, text);
            if (auto it = Entries.find(key); it != Entries.end()) {
                UseOrder.splice(UseOrder.begin(), UseOrder, it->second.Use);
                return &it->second;
            }
            const FontEntry& f = Fonts[(size_t)handle];
            const auto cps = Decode(text);
            TextEntry e;
            e.Pad = std::ceil(f.Edge * RasterScale) + 2.0f;
            const float px = f.Size * RasterScale;
            const int w = (int)std::ceil(Measure(f, cps) * RasterScale + e.Pad * 2) + 2;
            const int h = (int)std::ceil((f.Ascent + f.Descent) * RasterScale + e.Pad * 2);
            if (w <= 0 || h <= 0 || w > 8192 || h > 4096) { return nullptr; }
            std::vector<uint8_t> mask((size_t)w * h, 0);
            const float baseline = e.Pad + f.Ascent * RasterScale;
            float pen = e.Pad;
            std::vector<uint8_t> glyph;
            for (size_t i = 0; i < cps.size(); ++i) {
                const FontFile* file = FontFor(f, cps[i]);
                if (!file) { continue; }
                const float s = ScaleOf(file, px);
                int advance = 0, lsb = 0;
                stbtt_GetCodepointHMetrics(&file->Info, cps[i], &advance, &lsb);
                int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
                const float shift = pen - std::floor(pen);
                stbtt_GetCodepointBitmapBoxSubpixel(&file->Info, cps[i], s, s, shift, 0, &x0, &y0, &x1, &y1);
                const int gw = x1 - x0, gh = y1 - y0;
                if (gw > 0 && gh > 0) {
                    glyph.assign((size_t)gw * gh, 0);
                    stbtt_MakeCodepointBitmapSubpixel(&file->Info, glyph.data(), gw, gh, gw, s, s, shift, 0, cps[i]);
                    const int ox = (int)std::floor(pen) + x0, oy = (int)std::lround(baseline) + y0;
                    for (int y = 0; y < gh; ++y) {
                        const int ty = oy + y;
                        if (ty < 0 || ty >= h) { continue; }
                        for (int x = 0; x < gw; ++x) {
                            const int tx = ox + x;
                            if (tx < 0 || tx >= w) { continue; }
                            uint8_t& d = mask[(size_t)ty * w + tx];
                            d = std::max(d, glyph[(size_t)y * gw + x]);
                        }
                    }
                }
                pen += advance * s;
                if (i + 1 < cps.size() && FontFor(f, cps[i + 1]) == file) { pen += stbtt_GetCodepointKernAdvance(&file->Info, cps[i], cps[i + 1]) * s; }
            }
            if (f.Bold) { mask = Dilate(mask, w, h, RasterScale * 0.5f); }
            e.Fill = MaskTexture(mask, w, h);
            if (f.Edge > 0) { e.Outline = MaskTexture(Dilate(mask, w, h, f.Edge * RasterScale), w, h); }
            e.Bytes = (size_t)w * h * 4 * (e.Outline ? 2 : 1);
            UseOrder.push_front(key);
            e.Use = UseOrder.begin();
            TotalBytes += e.Bytes;
            auto [it, inserted] = Entries.emplace(key, std::move(e));
            Trim();
            auto found = Entries.find(key);
            return found != Entries.end() ? &found->second : nullptr;
        }
        void ForgetFont(int handle) {
            const std::string prefix = std::to_string(handle) + '\x1f';
            for (auto it = Entries.begin(); it != Entries.end();) {
                if (it->first.starts_with(prefix)) { TotalBytes -= it->second.Bytes; UseOrder.erase(it->second.Use); it = Entries.erase(it); }
                else { ++it; }
            }
            Widths.clear();
        }
    }

    bool Init() { return SystemFont()->Ok || true; }
    void Shutdown() {
        Entries.clear();
        UseOrder.clear();
        TotalBytes = 0;
        Widths.clear();
        Fonts.clear();
        Default = -1;
    }

    int OpenFont(const FontOptions& o) {
        FontEntry e;
        if (!o.File.empty()) { e.File = LoadFile(o.File, 0); }
        if ((!e.File || !e.File->Ok) && !o.Name.empty()) { e.File = FindByName(o.Name); }
        if (!e.File || !e.File->Ok) { e.File = SystemFont(); }
        if (!e.File || !e.File->Ok) { return -1; }
        e.Size = std::max(o.Size, 1.0f);
        e.Edge = std::max(o.Edge, 0);
        e.Bold = o.Thick >= 8;      // DxLib の太さ (0～9、既定 6) で 8 以上を太字にする
        int ascent = 0, descent = 0, gap = 0;
        stbtt_GetFontVMetrics(&e.File->Info, &ascent, &descent, &gap);
        const float s = stbtt_ScaleForMappingEmToPixels(&e.File->Info, e.Size);
        e.Ascent = ascent * s;
        e.Descent = -descent * s;
        e.LineGap = gap * s;
        if (e.Ascent + e.Descent <= 0) { e.Ascent = e.Size * 0.88f; e.Descent = e.Size * 0.12f; }
        e.OffsetY = (e.Size - (e.Ascent + e.Descent)) * 0.5f;
        e.Used = true;
        for (int i = 0; i < (int)Fonts.size(); ++i) {
            if (!Fonts[(size_t)i].Used) { Fonts[(size_t)i] = std::move(e); return i; }
        }
        Fonts.push_back(std::move(e));
        return (int)Fonts.size() - 1;
    }
    void CloseFont(int handle) {
        if (!IsValid(handle)) { return; }
        ForgetFont(handle);
        Fonts[(size_t)handle] = FontEntry{};
    }
    bool IsValid(int handle) { return handle >= 0 && handle < (int)Fonts.size() && Fonts[(size_t)handle].Used; }
    float Size(int handle) { return IsValid(handle) ? Fonts[(size_t)handle].Size : 0.0f; }

    int Width(int handle, std::string_view text) {
        if (!IsValid(handle) || text.empty()) { return 0; }
        if (text.find('\n') != std::string_view::npos) {
            int widest = 0;
            for (size_t start = 0; start < text.size();) {
                const auto end = text.find('\n', start);
                auto line = text.substr(start, end == std::string_view::npos ? text.size() - start : end - start);
                if (line.ends_with('\r')) { line.remove_suffix(1); }
                widest = std::max(widest, Width(handle, line));
                if (end == std::string_view::npos) { break; }
                start = end + 1;
            }
            return widest;
        }
        const std::string key = Key(handle, text);
        if (auto it = Widths.find(key); it != Widths.end()) { return it->second; }
        const int w = (int)std::lround(Measure(Fonts[(size_t)handle], Decode(text)));
        if (Widths.size() >= MaxWidths) { Widths.clear(); }
        Widths.emplace(key, w);
        return w;
    }

    void Draw(int handle, float x, float y, std::string_view text, gfx::Color color, gfx::Color edge, float scalex, float scaley) {
        if (!IsValid(handle) || text.empty()) { return; }
        if (!std::isfinite(scalex) || !std::isfinite(scaley) || scalex <= 0 || scaley <= 0) { return; }
        if (text.find('\n') != std::string_view::npos) {
            const auto& f = Fonts[(size_t)handle];
            const float lineHeight = (f.Ascent + f.Descent + f.LineGap) * scaley;
            for (size_t start = 0; start < text.size();) {
                const auto end = text.find('\n', start);
                auto line = text.substr(start, end == std::string_view::npos ? text.size() - start : end - start);
                if (line.ends_with('\r')) { line.remove_suffix(1); }
                Draw(handle, x, y, line, color, edge, scalex, scaley);
                y += lineHeight;
                if (end == std::string_view::npos) { break; }
                start = end + 1;
            }
            return;
        }
        TextEntry* e = GetText(handle, text);
        if (!e || !e->Fill) { return; }
        const auto& f = Fonts[(size_t)handle];
        const int alpha = gfx::CurrentBlend() == gfx::Blend::None ? 255 : gfx::CurrentBlendParam();
        const float left = x - e->Pad / RasterScale * scalex, top = y + f.OffsetY * scaley - e->Pad / RasterScale * scaley;
        auto draw = [&](const gfx::Texture& t, gfx::Color tint) {
            if (!t) { return; }
            andr::DrawTinted(t, left, top, left + t.Width() / RasterScale * scalex, top + t.Height() / RasterScale * scaley, tint, alpha);
        };
        draw(e->Outline, edge);
        draw(e->Fill, color);
    }

    int DefaultFont() {
        if (!IsValid(Default)) {
            FontOptions o;
            o.Size = 16;
            Default = OpenFont(o);
        }
        return Default;
    }
    void DrawFormat(float x, float y, gfx::Color color, const char* format, ...) {
        char buf[2048];
        va_list args;
        va_start(args, format);
        std::vsnprintf(buf, sizeof(buf), format, args);
        va_end(args);
        Draw(DefaultFont(), x, y, buf, color);
    }
    void RegisterFontFile(const std::string& path) {
        if (std::ranges::find(Registered, path) != Registered.end()) { return; }
        Registered.push_back(path);
        // 足したフォントも使って作り直す
        Fallbacks.clear();
        Entries.clear();
        UseOrder.clear();
        TotalBytes = 0;
        Widths.clear();
    }
}
