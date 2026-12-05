#pragma once
// 描画の共通部分 (Windows の Direct3D 12 版と Android の OpenGL ES 版で同じもの)。ゲームからは使わない。
// 合成モード・明るさ・足す色の状態、図形の形、画像の分割・描き方は Platform/GfxShared.cpp にまとめ、
// 各実装は「四角形を 1 つ積む」「三角形を積む」「テクスチャの大きさ」だけを用意する。
#include "Gfx.hpp"
#include <cstddef>
#include <cstdint>

namespace gfx::shared {
    // 描画の状態 (DxLib の SetDrawBlendMode / SetDrawBright / SetDrawAddColor に当たる)
    struct DrawState {
        Blend Mode = Blend::None;
        int Param = 255;
        int BrightR = 255, BrightG = 255, BrightB = 255;
        int AddR = 0, AddG = 0, AddB = 0;
    };
    extern DrawState Draw;

    // 合成の種類 (どちらの実装も同じ並び)。None でも画像のアルファは使うので通常のアルファ合成にする
    enum Pso { PsoOpaque, PsoAlpha, PsoAdd, PsoSub, PsoMul, PsoCount };
    inline int PsoFor(Blend b) {
        switch (b) {
        case Blend::Add: return PsoAdd;
        case Blend::Sub: return PsoSub;
        case Blend::Mul: return PsoMul;
        default: return PsoAlpha;
        }
    }
    inline uint32_t AlphaByte() { return (uint32_t)(Draw.Mode == Blend::None ? 255 : Draw.Param); }

    struct PrimVertex { float X, Y; uint32_t C; };     // 図形の頂点 (色は R8G8B8A8)

    // ---- 各実装が用意するもの ----
    // 4 隅 (左上・右上・右下・左下) と画像の範囲 (UV) の四角形を積む。color・add は R8G8B8A8
    void EmitQuad(TextureObject* tex, int pso, const float* xy, float u0, float v0, float u1, float v1, uint32_t color, uint32_t add);
    // 白い 1 画素のテクスチャで三角形 (indices の 3 つずつ) を積む
    void EmitTriangles(const PrimVertex* verts, const int* indices, size_t count, int pso);
    bool TextureSize(const TextureObject* tex, int& width, int& height);

    // ウィンドウ (ow × oh) の中で、論理解像度 (lw × lh) の画面を縦横比を保って中央に置く位置
    inline void FitRect(float ow, float oh, int lw, int lh, float& x, float& y, float& w, float& h) {
        const float sx = ow / (float)(lw > 0 ? lw : 1), sy = oh / (float)(lh > 0 ? lh : 1);
        const float scale = sx < sy ? sx : sy;
        w = lw * scale; h = lh * scale;
        x = (ow - w) * 0.5f; y = (oh - h) * 0.5f;
    }
}
