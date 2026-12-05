#pragma once
// Android の実装 (Platform/Android) の中だけで共有するもの。ゲームからは使わない。
#include "../Gfx.hpp"
#include <cstdint>

struct android_app;
struct ANativeWindow;

namespace andr {
    // native_app_glue のアプリ (android_main で受け取ったもの)
    android_app* App();
    void Attach(android_app* app);
    // 描画先のウィンドウ (アプリが裏にある間は nullptr)
    ANativeWindow* Window();
    // ウィンドウができるまでイベントを処理して待つ (終了の要求が来たら false)
    bool WaitForWindow();

    // ---- Gfx.cpp が受け取る、ウィンドウの出入り ----
    void SurfaceCreated(ANativeWindow* window);
    void SurfaceDestroyed();
    void SurfaceResized();

    // 文字のテクスチャを色付きで描く (Text.cpp から。合成は通常のアルファ)
    void DrawTinted(const gfx::Texture& t, float l, float tp, float r, float b, gfx::Color color, int alpha);

    // CLOCK_MONOTONIC のナノ秒 (タッチ・キーのイベントの時刻と同じ時計)
    int64_t NowNs();
}
