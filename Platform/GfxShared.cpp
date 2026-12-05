// 描画の共通部分 (Windows の Direct3D 12 版と Android の OpenGL ES 版で同じもの)。
// 図形は外側 1px を透明へ薄くしてアンチエイリアスに近づける。画像は四角形 1 つにして各実装に積ませる。
#include "GfxShared.hpp"
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace gfx {
    namespace shared {
        DrawState Draw;
    }
    namespace {
        using namespace shared;
        std::vector<PrimVertex> PrimVerts;
        std::vector<int> PrimIndices;

        uint32_t PrimColor(Color c) {
            // 8bit 色同士の積を最近傍丸めする。float への変換と lround を描画ごとに繰り返さない。
            return (uint32_t)((R(c) * Draw.BrightR + 127) / 255)
                | ((uint32_t)((G(c) * Draw.BrightG + 127) / 255) << 8)
                | ((uint32_t)((B(c) * Draw.BrightB + 127) / 255) << 16) | (AlphaByte() << 24);
        }
        int AddVertex(float x, float y, uint32_t c) { PrimVerts.push_back({ x, y, c }); return (int)PrimVerts.size() - 1; }
        void AddTri(int a, int b, int c) { PrimIndices.push_back(a); PrimIndices.push_back(b); PrimIndices.push_back(c); }
        void FlushPrim() {
            if (!PrimIndices.empty()) { EmitTriangles(PrimVerts.data(), PrimIndices.data(), PrimIndices.size(), PsoFor(Draw.Mode)); }
            PrimVerts.clear();
            PrimIndices.clear();
        }
        void Strip(float x1, float y1, float x2, float y2, float thickness, uint32_t c) {
            const float dx = x2 - x1, dy = y2 - y1, len = std::sqrt(dx * dx + dy * dy);
            if (len <= 0.0001f) { return; }
            const float nx = -dy / len, ny = dx / len, h = std::max(thickness, 1.0f) * 0.5f, f = h + 1.0f;
            const uint32_t edge = c & 0x00FFFFFFu;
            const int o0 = AddVertex(x1 + nx * f, y1 + ny * f, edge), i0 = AddVertex(x1 + nx * h, y1 + ny * h, c);
            const int i1 = AddVertex(x1 - nx * h, y1 - ny * h, c), o1 = AddVertex(x1 - nx * f, y1 - ny * f, edge);
            const int o2 = AddVertex(x2 + nx * f, y2 + ny * f, edge), i2 = AddVertex(x2 + nx * h, y2 + ny * h, c);
            const int i3 = AddVertex(x2 - nx * h, y2 - ny * h, c), o3 = AddVertex(x2 - nx * f, y2 - ny * f, edge);
            AddTri(o0, i0, o2); AddTri(i0, i2, o2);
            AddTri(i0, i1, i2); AddTri(i1, i3, i2);
            AddTri(i1, o1, i3); AddTri(o1, o3, i3);
        }
        void DrawTextureVerts(const Texture& t, const float* xy) {
            if (!t) { return; }
            TextureObject* o = t.Tex.get();
            int w = 0, h = 0;
            if (!TextureSize(o, w, h) || w <= 0 || h <= 0) { return; }
            const float u0 = t.Src.x / w, v0 = t.Src.y / h, u1 = (t.Src.x + t.Src.w) / w, v1 = (t.Src.y + t.Src.h) / h;
            const uint32_t color = (uint32_t)Draw.BrightR | ((uint32_t)Draw.BrightG << 8) | ((uint32_t)Draw.BrightB << 16) | (AlphaByte() << 24);
            const uint32_t add = (uint32_t)Draw.AddR | ((uint32_t)Draw.AddG << 8) | ((uint32_t)Draw.AddB << 16);
            EmitQuad(o, PsoFor(Draw.Mode), xy, u0, v0, u1, v1, color, add);
        }
    }

    void SetBlend(Blend mode, int param) { Draw.Mode = mode; Draw.Param = std::clamp(param, 0, 255); }
    Blend CurrentBlend() { return Draw.Mode; }
    int CurrentBlendParam() { return Draw.Param; }
    void SetBright(int r, int g, int b) { Draw.BrightR = std::clamp(r, 0, 255); Draw.BrightG = std::clamp(g, 0, 255); Draw.BrightB = std::clamp(b, 0, 255); }
    void GetBright(int& r, int& g, int& b) { r = Draw.BrightR; g = Draw.BrightG; b = Draw.BrightB; }
    void SetAddColor(int r, int g, int b) { Draw.AddR = std::clamp(r, 0, 255); Draw.AddG = std::clamp(g, 0, 255); Draw.AddB = std::clamp(b, 0, 255); }

    void Line(float x1, float y1, float x2, float y2, Color color, float thickness) {
        Strip(x1, y1, x2, y2, thickness, PrimColor(color));
        FlushPrim();
    }
    void Box(float l, float t, float r, float b, Color color, bool fill, float thickness) {
        if (r < l) { std::swap(l, r); }
        if (b < t) { std::swap(t, b); }
        const uint32_t c = PrimColor(color);
        if (fill) {
            const int a = AddVertex(l, t, c), b1 = AddVertex(r, t, c), c1 = AddVertex(r, b, c), d = AddVertex(l, b, c);
            AddTri(a, b1, c1); AddTri(a, c1, d);
        }
        else {
            const float h = thickness * 0.5f;
            Strip(l - h, t, r + h, t, thickness, c); Strip(r, t, r, b, thickness, c);
            Strip(r + h, b, l - h, b, thickness, c); Strip(l, b, l, t, thickness, c);
        }
        FlushPrim();
    }
    void Oval(float cx, float cy, float rx, float ry, int segments, Color color, bool fill, float thickness) {
        segments = std::clamp(segments, 8, 256);
        const uint32_t c = PrimColor(color);
        const uint32_t edge = c & 0x00FFFFFFu;
        constexpr float pi2 = 6.28318530718f;
        if (fill) {
            const int center = AddVertex(cx, cy, c);
            int prevIn = -1, prevOut = -1, firstIn = -1, firstOut = -1;
            for (int i = 0; i <= segments; ++i) {
                const float a = pi2 * i / segments, ca = std::cos(a), sa = std::sin(a);
                const int in = i == segments ? firstIn : AddVertex(cx + ca * rx, cy + sa * ry, c);
                const int out = i == segments ? firstOut : AddVertex(cx + ca * (rx + 1), cy + sa * (ry + 1), edge);
                if (i == 0) { firstIn = in; firstOut = out; }
                else { AddTri(center, prevIn, in); AddTri(prevIn, prevOut, out); AddTri(prevIn, out, in); }
                prevIn = in; prevOut = out;
            }
        }
        else {
            for (int i = 0; i < segments; ++i) {
                const float a0 = pi2 * i / segments, a1 = pi2 * (i + 1) / segments;
                Strip(cx + std::cos(a0) * rx, cy + std::sin(a0) * ry, cx + std::cos(a1) * rx, cy + std::sin(a1) * ry, thickness, c);
            }
        }
        FlushPrim();
    }
    void Circle(float cx, float cy, float r, int segments, Color color, bool fill, float thickness) { Oval(cx, cy, r, r, segments, color, fill, thickness); }
    void Triangle(float x1, float y1, float x2, float y2, float x3, float y3, Color color, bool fill) {
        const uint32_t c = PrimColor(color);
        if (fill) { AddTri(AddVertex(x1, y1, c), AddVertex(x2, y2, c), AddVertex(x3, y3, c)); }
        else { Strip(x1, y1, x2, y2, 1, c); Strip(x2, y2, x3, y3, 1, c); Strip(x3, y3, x1, y1, 1, c); }
        FlushPrim();
    }
    void Pixel(float x, float y, Color color) { Box(x, y, x + 1, y + 1, color, true); }

    std::vector<Texture> Divide(const Texture& source, int nx, int ny, float cw, float ch) {
        std::vector<Texture> out;
        if (!source || nx <= 0 || ny <= 0) { return out; }
        out.reserve((size_t)nx * ny);
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) { out.push_back(SubTexture(source, source.Src.x + cw * x, source.Src.y + ch * y, cw, ch)); }
        }
        return out;
    }
    std::vector<Texture> LoadDivTexture(const std::string& path, int nx, int ny, float cw, float ch) { return Divide(LoadTexture(path), nx, ny, cw, ch); }
    Texture SubTexture(const Texture& source, float x, float y, float w, float h) {
        Texture t = source;
        t.Src = { x, y, w, h };
        return t;
    }

    void DrawTexture(const Texture& t, float l, float tp, float r, float b) {
        const float xy[8] = { l, tp, r, tp, r, b, l, b };
        DrawTextureVerts(t, xy);
    }
    void DrawTextureRect(const Texture& t, float x, float y, float sx, float sy, float sw, float sh) {
        if (!t) { return; }
        DrawTexture(SubTexture(t, t.Src.x + sx, t.Src.y + sy, sw, sh), x, y, x + sw, y + sh);
    }
    void DrawTexturePart(const Texture& t, float l, float tp, float r, float b, float sx, float sy, float sw, float sh) {
        if (!t) { return; }
        DrawTexture(SubTexture(t, t.Src.x + sx, t.Src.y + sy, sw, sh), l, tp, r, b);
    }
    void DrawTextureQuad(const Texture& t, float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4) {
        const float xy[8] = { x1, y1, x2, y2, x3, y3, x4, y4 };
        DrawTextureVerts(t, xy);
    }
    void DrawTextureRotated(const Texture& t, float cx, float cy, float scale, float angle, bool flipx) {
        if (!t) { return; }
        const float hw = t.Src.w * scale * 0.5f * (flipx ? -1.0f : 1.0f), hh = t.Src.h * scale * 0.5f;
        const float c = std::cos(angle), s = std::sin(angle);
        auto px = [&](float x, float y) { return cx + x * c - y * s; };
        auto py = [&](float x, float y) { return cy + x * s + y * c; };
        DrawTextureQuad(t, px(-hw, -hh), py(-hw, -hh), px(hw, -hh), py(hw, -hh), px(hw, hh), py(hw, hh), px(-hw, hh), py(-hw, hh));
    }
}
