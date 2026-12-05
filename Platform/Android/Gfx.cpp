// 描画 (Android: EGL + OpenGL ES 3.0)。Windows の Direct3D 12 版 (Platform/Win/Gfx.cpp) と同じ作り:
// 四角形・図形を 1 本の頂点の列にまとめて送り、テクスチャ・合成モード・描画範囲が変わる時だけ描く。
// 描画はすべてスキンの解像度の画面用テクスチャ (FBO) に行い、Present でウィンドウへ縦横比を保って拡大する。
// テクスチャの行 0 は画像の上端 (読み込んだ画像も描画先のテクスチャも同じ向き)。
#include "AndroidInternal.hpp"
#include "../Sys.hpp"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/native_window.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_HDR
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace gfx {
    struct TextureObject {
        GLuint Tex = 0, Fbo = 0;
        int W = 0, H = 0;
        ~TextureObject();
    };

    namespace {
        constexpr size_t MaxBatchVertices = 6 * 16384;
        enum Pso { PsoOpaque, PsoAlpha, PsoAdd, PsoSub, PsoMul };
        struct Vertex {
            float X, Y, U, V;
            uint32_t Color;     // R8G8B8A8 (明るさ・アルファ)
            uint32_t Add;       // R8G8B8A8 (画像に足す色)
        };
        static_assert(sizeof(Vertex) == 24);
        struct PrimVertex { float X, Y; uint32_t C; };

        struct State {
            bool Alive = false;
            std::string Error;
            EGLDisplay Display = EGL_NO_DISPLAY;
            EGLConfig Config = nullptr;
            EGLContext Context = EGL_NO_CONTEXT;
            EGLSurface Surface = EGL_NO_SURFACE;
            int SurfaceW = 0, SurfaceH = 0;
            bool ResizePending = false;
            bool VSync = true;
            int SwapInterval = -1;
            bool Bgra = false;                  // GL_EXT_texture_format_BGRA8888 (ARGB8888 をそのまま送れる)
            GLuint Program = 0, Vbo = 0, Vao = 0;
            GLint UScale = -1, UOffset = -1;
            int LogicalW = 1280, LogicalH = 720;
            Blend Mode = Blend::None;
            int Param = 255;
            int BrightR = 255, BrightG = 255, BrightB = 255;
            int AddR = 0, AddG = 0, AddB = 0;
            bool ClipOn = false;
            int ClipL = 0, ClipT = 0, ClipR = 0, ClipB = 0;
            Texture Canvas, White;
            const Texture* Target = nullptr;
            std::vector<Vertex> Batch;
            TextureObject* BatchTex = nullptr;
            int BatchPso = -1, BoundPso = -2;
            std::deque<Image> ReadQueue;        // ReadPixelsAsync の結果 (同期で読み出す)
            int RefreshRate = 0;
        } S;
        std::vector<PrimVertex> PrimVerts;
        std::vector<int> PrimIndices;

        uint32_t AlphaByte() { return (uint32_t)(S.Mode == Blend::None ? 255 : S.Param); }
        int PsoFor(Blend b) {
            switch (b) {
            case Blend::Add: return PsoAdd;
            case Blend::Sub: return PsoSub;
            case Blend::Mul: return PsoMul;
            default: return PsoAlpha;
            }
        }
        TextureObject* TargetObject() { return S.Target && S.Target->Tex ? S.Target->Tex.get() : S.Canvas.Tex.get(); }
        bool Current() { return S.Alive && S.Surface != EGL_NO_SURFACE; }

        const char* VertexSource = R"(#version 300 es
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aCol;
layout(location = 3) in vec4 aAdd;
uniform vec2 uScale;
uniform vec2 uOffset;
out vec2 vUv;
out vec4 vCol;
out vec4 vAdd;
void main() {
    gl_Position = vec4(aPos * uScale + uOffset, 0.0, 1.0);
    vUv = aUv; vCol = aCol; vAdd = aAdd;
}
)";
        const char* FragmentSource = R"(#version 300 es
precision mediump float;
in vec2 vUv;
in vec4 vCol;
in vec4 vAdd;
uniform sampler2D uTex;
out vec4 oColor;
void main() {
    vec4 t = texture(uTex, vUv);
    // DxLib の SetDrawBright / SetDrawAddColor: min(色 x 明るさ + 足す色, 1)
    oColor = vec4(min(t.rgb * vCol.rgb + vAdd.rgb, 1.0), t.a * vCol.a);
}
)";
        GLuint Compile(GLenum type, const char* source) {
            GLuint s = glCreateShader(type);
            glShaderSource(s, 1, &source, nullptr);
            glCompileShader(s);
            GLint ok = 0;
            glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                char log[1024] = {};
                glGetShaderInfoLog(s, sizeof(log), nullptr, log);
                S.Error = std::string("shader: ") + log;
                glDeleteShader(s);
                return 0;
            }
            return s;
        }
        bool CreatePipeline() {
            GLuint vs = Compile(GL_VERTEX_SHADER, VertexSource), fs = Compile(GL_FRAGMENT_SHADER, FragmentSource);
            if (!vs || !fs) { return false; }
            S.Program = glCreateProgram();
            glAttachShader(S.Program, vs);
            glAttachShader(S.Program, fs);
            glLinkProgram(S.Program);
            glDeleteShader(vs);
            glDeleteShader(fs);
            GLint ok = 0;
            glGetProgramiv(S.Program, GL_LINK_STATUS, &ok);
            if (!ok) { S.Error = "program link"; return false; }
            glUseProgram(S.Program);
            S.UScale = glGetUniformLocation(S.Program, "uScale");
            S.UOffset = glGetUniformLocation(S.Program, "uOffset");
            glUniform1i(glGetUniformLocation(S.Program, "uTex"), 0);
            glGenVertexArrays(1, &S.Vao);
            glBindVertexArray(S.Vao);
            glGenBuffers(1, &S.Vbo);
            glBindBuffer(GL_ARRAY_BUFFER, S.Vbo);
            glBufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * MaxBatchVertices, nullptr, GL_STREAM_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, X));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, U));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)offsetof(Vertex, Color));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)offsetof(Vertex, Add));
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
            return true;
        }
        void ApplyPso(int pso) {
            if (S.BoundPso == pso) { return; }
            S.BoundPso = pso;
            if (pso == PsoOpaque) { glDisable(GL_BLEND); return; }
            glEnable(GL_BLEND);
            // 合成は D3D12 版と同じ (アルファは乗算しない値として扱う)
            switch (pso) {
            case PsoAlpha:
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                break;
            case PsoAdd:
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
                break;
            case PsoSub:
                glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
                break;
            case PsoMul:
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                break;
            default: break;
            }
        }
        // 描画先の画素座標 → クリップ座標。画面用テクスチャなどの FBO は行 0 が上端になるよう上下をそのまま、
        // ウィンドウ (既定のフレームバッファ) は上下を反転する
        void SetTransform(int w, int h, bool window) {
            glUniform2f(S.UScale, 2.0f / std::max(w, 1), (window ? -2.0f : 2.0f) / std::max(h, 1));
            glUniform2f(S.UOffset, -1.0f, window ? 1.0f : -1.0f);
        }
        void ApplyScissor() {
            TextureObject* t = TargetObject();
            if (!S.ClipOn || !t) { glDisable(GL_SCISSOR_TEST); return; }
            glEnable(GL_SCISSOR_TEST);
            const int l = std::clamp(S.ClipL, 0, t->W), tp = std::clamp(S.ClipT, 0, t->H);
            const int r = std::clamp(S.ClipR, l, t->W), b = std::clamp(S.ClipB, tp, t->H);
            glScissor(l, tp, r - l, b - tp);
        }
        void BindTarget() {
            TextureObject* t = TargetObject();
            if (!t) { return; }
            glBindFramebuffer(GL_FRAMEBUFFER, t->Fbo);
            glViewport(0, 0, t->W, t->H);
            SetTransform(t->W, t->H, false);
            ApplyScissor();
        }
        void Flush() {
            if (S.Batch.empty()) { return; }
            if (Current() && S.BatchTex) {
                ApplyPso(S.BatchPso);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, S.BatchTex->Tex);
                glBindBuffer(GL_ARRAY_BUFFER, S.Vbo);
                // 毎回新しい領域として送る (前の描画が使い終わるのを待たない)
                glBufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * MaxBatchVertices, nullptr, GL_STREAM_DRAW);
                glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(sizeof(Vertex) * S.Batch.size()), S.Batch.data());
                glDrawArrays(GL_TRIANGLES, 0, (GLsizei)S.Batch.size());
            }
            S.Batch.clear();
        }
        Vertex* Reserve(size_t n, TextureObject* tex, int pso) {
            if (!Current() || !tex || !tex->Tex) { return nullptr; }
            if (tex == TargetObject()) { return nullptr; }     // 描画先そのものは読めない
            if (S.BatchTex != tex || S.BatchPso != pso || S.Batch.size() + n > MaxBatchVertices) { Flush(); }
            S.BatchTex = tex;
            S.BatchPso = pso;
            const size_t old = S.Batch.size();
            S.Batch.resize(old + n);
            return S.Batch.data() + old;
        }
        void EmitQuad(TextureObject* tex, int pso, const float* xy, float u0, float v0, float u1, float v1, uint32_t color, uint32_t add) {
            // 透明な通常・加算・減算の描画は結果を変えない。乗算と上書きは RGB に影響するので省かない。
            if ((color >> 24) == 0 && (pso == PsoAlpha || pso == PsoAdd || pso == PsoSub)) { return; }
            if (const auto* target = TargetObject()) {
                const float left = S.ClipOn ? (float)std::max(0, S.ClipL) : 0.0f;
                const float top = S.ClipOn ? (float)std::max(0, S.ClipT) : 0.0f;
                const float right = S.ClipOn ? (float)std::min(target->W, S.ClipR) : (float)target->W;
                const float bottom = S.ClipOn ? (float)std::min(target->H, S.ClipB) : (float)target->H;
                if ((xy[0] < left && xy[2] < left && xy[4] < left && xy[6] < left)
                    || (xy[0] > right && xy[2] > right && xy[4] > right && xy[6] > right)
                    || (xy[1] < top && xy[3] < top && xy[5] < top && xy[7] < top)
                    || (xy[1] > bottom && xy[3] > bottom && xy[5] > bottom && xy[7] > bottom)) { return; }
            }
            Vertex* v = Reserve(6, tex, pso);
            if (!v) { return; }
            const Vertex a{ xy[0], xy[1], u0, v0, color, add }, b{ xy[2], xy[3], u1, v0, color, add };
            const Vertex c{ xy[4], xy[5], u1, v1, color, add }, d{ xy[6], xy[7], u0, v1, color, add };
            v[0] = a; v[1] = b; v[2] = c; v[3] = a; v[4] = c; v[5] = d;
        }

        // ---- 図形 (D3D12 版と同じ形: 外側 1px を透明へ薄くしてアンチエイリアスに近づける) ----
        uint32_t PrimColor(Color c) {
            return (uint32_t)((R(c) * S.BrightR + 127) / 255)
                | ((uint32_t)((G(c) * S.BrightG + 127) / 255) << 8)
                | ((uint32_t)((B(c) * S.BrightB + 127) / 255) << 16) | (AlphaByte() << 24);
        }
        int AddVertex(float x, float y, uint32_t c) { PrimVerts.push_back({ x, y, c }); return (int)PrimVerts.size() - 1; }
        void AddTri(int a, int b, int c) { PrimIndices.push_back(a); PrimIndices.push_back(b); PrimIndices.push_back(c); }
        void FlushPrim() {
            if (!PrimIndices.empty() && S.White) {
                TextureObject* white = S.White.Tex.get();
                if (Vertex* v = Reserve(PrimIndices.size(), white, PsoFor(S.Mode))) {
                    for (size_t i = 0; i < PrimIndices.size(); ++i) {
                        const PrimVertex& p = PrimVerts[(size_t)PrimIndices[i]];
                        v[i] = { p.X, p.Y, 0.5f, 0.5f, p.C, 0 };
                    }
                }
            }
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
            if (o->W <= 0 || o->H <= 0) { return; }
            const float u0 = t.Src.x / o->W, v0 = t.Src.y / o->H, u1 = (t.Src.x + t.Src.w) / o->W, v1 = (t.Src.y + t.Src.h) / o->H;
            const uint32_t color = (uint32_t)S.BrightR | ((uint32_t)S.BrightG << 8) | ((uint32_t)S.BrightB << 16) | (AlphaByte() << 24);
            const uint32_t add = (uint32_t)S.AddR | ((uint32_t)S.AddG << 8) | ((uint32_t)S.AddB << 16);
            EmitQuad(o, PsoFor(S.Mode), xy, u0, v0, u1, v1, color, add);
        }

        // ---- テクスチャ ----
        // ARGB8888 (メモリでは B, G, R, A の順) を GL に送る。BGRA を受け付けない GPU では RGBA に並べ替える
        void UploadPixels(TextureObject* o, const void* pixels, int pitch, bool create) {
            glBindTexture(GL_TEXTURE_2D, o->Tex);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            const bool packed = pitch == o->W * 4;
            std::vector<uint8_t> converted;
            const void* data = pixels;
            if (!S.Bgra || !packed) {
                converted.resize((size_t)o->W * o->H * 4);
                const uint8_t* src = (const uint8_t*)pixels;
                for (int y = 0; y < o->H; ++y) {
                    const uint8_t* row = src + (size_t)pitch * y;
                    uint8_t* out = converted.data() + (size_t)o->W * 4 * y;
                    if (S.Bgra) { std::memcpy(out, row, (size_t)o->W * 4); continue; }
                    for (int x = 0; x < o->W; ++x) { out[x * 4] = row[x * 4 + 2]; out[x * 4 + 1] = row[x * 4 + 1]; out[x * 4 + 2] = row[x * 4]; out[x * 4 + 3] = row[x * 4 + 3]; }
                }
                data = converted.data();
            }
            const GLenum format = S.Bgra ? GL_BGRA_EXT : GL_RGBA;
            if (create) { glTexImage2D(GL_TEXTURE_2D, 0, S.Bgra ? GL_BGRA_EXT : GL_RGBA8, o->W, o->H, 0, format, GL_UNSIGNED_BYTE, data); }
            else { glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, o->W, o->H, format, GL_UNSIGNED_BYTE, data); }
        }
        Texture MakeTexture(int w, int h, bool target, const void* pixels = nullptr) {
            if (!S.Alive || w <= 0 || h <= 0) { return {}; }
            Flush();
            auto o = std::make_shared<TextureObject>();
            o->W = w; o->H = h;
            glGenTextures(1, &o->Tex);
            glBindTexture(GL_TEXTURE_2D, o->Tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (target) {
                // 描画先は RGBA8 (FBO に付けられる形)。中身は透明な黒
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                glGenFramebuffers(1, &o->Fbo);
                glBindFramebuffer(GL_FRAMEBUFFER, o->Fbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, o->Tex, 0);
                glDisable(GL_SCISSOR_TEST);
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                BindTarget();
            }
            else if (pixels) { UploadPixels(o.get(), pixels, w * 4, true); }
            else {
                std::vector<uint32_t> zero((size_t)w * h, 0);
                UploadPixels(o.get(), zero.data(), w * 4, true);
            }
            Texture t;
            t.Tex = o;
            t.Src = { 0, 0, (float)w, (float)h };
            return t;
        }
        // stb_image は RGBA で返すので ARGB8888 (B, G, R, A) にする
        Image FromStb(unsigned char* rgba, int w, int h) {
            Image img;
            if (!rgba) { return img; }
            img.W = w; img.H = h;
            img.Pixels.resize((size_t)w * h);
            for (size_t i = 0; i < img.Pixels.size(); ++i) {
                const unsigned char* p = rgba + i * 4;
                img.Pixels[i] = ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
            }
            stbi_image_free(rgba);
            return img;
        }
        Image DecodeFile(const std::string& path) { int w = 0, h = 0, n = 0; return FromStb(stbi_load(path.c_str(), &w, &h, &n, 4), w, h); }
        Image DecodeMemory(const void* data, size_t size) {
            int w = 0, h = 0, n = 0;
            return FromStb(stbi_load_from_memory((const stbi_uc*)data, (int)size, &w, &h, &n, 4), w, h);
        }
        Texture FromImage(const Image& img) { return img ? MakeTexture(img.W, img.H, false, img.Pixels.data()) : Texture{}; }

        // ---- EGL ----
        bool CreateSurface(ANativeWindow* window) {
            if (S.Display == EGL_NO_DISPLAY || !window) { return false; }
            S.Surface = eglCreateWindowSurface(S.Display, S.Config, window, nullptr);
            if (S.Surface == EGL_NO_SURFACE) { S.Error = "eglCreateWindowSurface"; return false; }
            if (!eglMakeCurrent(S.Display, S.Surface, S.Surface, S.Context)) { S.Error = "eglMakeCurrent"; return false; }
            eglQuerySurface(S.Display, S.Surface, EGL_WIDTH, &S.SurfaceW);
            eglQuerySurface(S.Display, S.Surface, EGL_HEIGHT, &S.SurfaceH);
            S.SwapInterval = -1;
            S.BoundPso = -2;
            return true;
        }
        void DestroySurface() {
            if (S.Display == EGL_NO_DISPLAY || S.Surface == EGL_NO_SURFACE) { return; }
            S.Batch.clear();
            // テクスチャを残すため、コンテキストは残して面だけ外す (画面の無いコンテキストとして続ける)
            eglMakeCurrent(S.Display, EGL_NO_SURFACE, EGL_NO_SURFACE, S.Context);
            eglDestroySurface(S.Display, S.Surface);
            S.Surface = EGL_NO_SURFACE;
        }
        bool CreateContext() {
            S.Display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
            if (S.Display == EGL_NO_DISPLAY || !eglInitialize(S.Display, nullptr, nullptr)) { S.Error = "eglInitialize"; return false; }
            const EGLint attrs[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 0, EGL_DEPTH_SIZE, 0, EGL_NONE };
            EGLint count = 0;
            if (!eglChooseConfig(S.Display, attrs, &S.Config, 1, &count) || count < 1) { S.Error = "eglChooseConfig"; return false; }
            const EGLint ctx[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
            S.Context = eglCreateContext(S.Display, S.Config, EGL_NO_CONTEXT, ctx);
            if (S.Context == EGL_NO_CONTEXT) { S.Error = "eglCreateContext (OpenGL ES 3.0)"; return false; }
            return true;
        }
        // ウィンドウの中で画面用テクスチャを表示する位置 (縦横比を保って中央に)
        void PresentRect(float ow, float oh, float& x, float& y, float& w, float& h) {
            const float scale = std::min(ow / S.LogicalW, oh / S.LogicalH);
            w = S.LogicalW * scale; h = S.LogicalH * scale;
            x = (ow - w) * 0.5f; y = (oh - h) * 0.5f;
        }
        int QueryRefreshRate() {
            // Java の getWindowManager().getDefaultDisplay().getRefreshRate()
            android_app* app = andr::App();
            if (!app || !app->activity || !app->activity->vm) { return 60; }
            JNIEnv* env = nullptr;
            bool attached = false;
            if (app->activity->vm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_EDETACHED) {
                if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { return 60; }
                attached = true;
            }
            float rate = 60;
            jclass activity = env->GetObjectClass(app->activity->clazz);
            jmethodID getWm = env->GetMethodID(activity, "getWindowManager", "()Landroid/view/WindowManager;");
            jobject wm = getWm ? env->CallObjectMethod(app->activity->clazz, getWm) : nullptr;
            if (wm) {
                jclass wmClass = env->GetObjectClass(wm);
                jmethodID getDisplay = env->GetMethodID(wmClass, "getDefaultDisplay", "()Landroid/view/Display;");
                jobject display = getDisplay ? env->CallObjectMethod(wm, getDisplay) : nullptr;
                if (display) {
                    jclass displayClass = env->GetObjectClass(display);
                    jmethodID getRate = env->GetMethodID(displayClass, "getRefreshRate", "()F");
                    if (getRate) { rate = env->CallFloatMethod(display, getRate); }
                    env->DeleteLocalRef(displayClass);
                    env->DeleteLocalRef(display);
                }
                env->DeleteLocalRef(wmClass);
                env->DeleteLocalRef(wm);
            }
            env->DeleteLocalRef(activity);
            if (env->ExceptionCheck()) { env->ExceptionClear(); }
            if (attached) { app->activity->vm->DetachCurrentThread(); }
            return std::clamp((int)std::lround(rate), 30, 240);
        }
    }

    TextureObject::~TextureObject() {
        // コンテキストが生きている間だけ GL の後始末をする (終了後は OS が回収する)
        if (S.Display == EGL_NO_DISPLAY || S.Context == EGL_NO_CONTEXT) { return; }
        if (S.BatchTex == this) { S.Batch.clear(); S.BatchTex = nullptr; }
        if (Fbo) { glDeleteFramebuffers(1, &Fbo); }
        if (Tex) { glDeleteTextures(1, &Tex); }
    }

    bool Init(const InitOptions& options) {
        S.LogicalW = std::max(options.Width, 1);
        S.LogicalH = std::max(options.Height, 1);
        S.VSync = options.VSync;
        if (!andr::WaitForWindow()) { S.Error = "ウィンドウがありません"; return false; }
        if (!CreateContext() || !CreateSurface(andr::Window())) { return false; }
        const char* ext = (const char*)glGetString(GL_EXTENSIONS);
        S.Bgra = ext && std::strstr(ext, "GL_EXT_texture_format_BGRA8888") != nullptr;
        if (!CreatePipeline()) { return false; }
        S.Alive = true;
        const uint32_t white = 0xFFFFFFFFu;
        S.White = MakeTexture(1, 1, false, &white);
        S.Canvas = MakeTexture(S.LogicalW, S.LogicalH, true);
        BindTarget();
        S.RefreshRate = QueryRefreshRate();
        return true;
    }
    void Shutdown() {
        if (!S.Alive) { return; }
        S.Batch.clear();
        S.Canvas = {};
        S.White = {};
        S.Target = nullptr;
        if (S.Program) { glDeleteProgram(S.Program); S.Program = 0; }
        if (S.Vbo) { glDeleteBuffers(1, &S.Vbo); S.Vbo = 0; }
        if (S.Vao) { glDeleteVertexArrays(1, &S.Vao); S.Vao = 0; }
        S.Alive = false;
        DestroySurface();
        if (S.Context != EGL_NO_CONTEXT) { eglMakeCurrent(S.Display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(S.Display, S.Context); }
        if (S.Display != EGL_NO_DISPLAY) { eglTerminate(S.Display); }
        S.Context = EGL_NO_CONTEXT;
        S.Display = EGL_NO_DISPLAY;
    }
    bool IsInit() { return S.Alive; }
    std::string LastError() { return S.Error; }
    const char* BackendName() { return "OpenGL ES 3.0"; }
    int RefreshRate() { return S.RefreshRate; }
    void RaiseWindow() {}

    void SetLogicalSize(int width, int height) {
        width = std::max(width, 1);
        height = std::max(height, 1);
        if (S.Canvas && width == S.LogicalW && height == S.LogicalH) { return; }
        S.LogicalW = width;
        S.LogicalH = height;
        if (!S.Alive) { return; }
        Flush();
        S.Canvas = MakeTexture(width, height, true);
        if (!S.Target) { BindTarget(); }
    }
    int LogicalWidth() { return S.LogicalW; }
    int LogicalHeight() { return S.LogicalH; }
    void SetVSync(bool on) { S.VSync = on; }
    void SetFullScreen(bool) {}
    bool IsFullScreen() { return true; }
    void SetWindowVisible(bool) {}
    void SetWindowTitle(const char*) {}
    void WindowToLogical(float wx, float wy, float& lx, float& ly) {
        lx = wx; ly = wy;
        if (S.SurfaceW <= 0 || S.SurfaceH <= 0) { return; }
        float x, y, w, h;
        PresentRect((float)S.SurfaceW, (float)S.SurfaceH, x, y, w, h);
        lx = w > 0 ? (wx - x) * S.LogicalW / w : wx;
        ly = h > 0 ? (wy - y) * S.LogicalH / h : wy;
    }
    void LogicalToWindow(float lx, float ly, float& wx, float& wy) {
        wx = lx; wy = ly;
        if (S.SurfaceW <= 0 || S.SurfaceH <= 0) { return; }
        float x, y, w, h;
        PresentRect((float)S.SurfaceW, (float)S.SurfaceH, x, y, w, h);
        wx = x + lx * w / S.LogicalW;
        wy = y + ly * h / S.LogicalH;
    }

    void Clear(Color color, int alpha) {
        if (!Current()) { return; }
        Flush();
        glDisable(GL_SCISSOR_TEST);     // D3D12 版と同じく描画範囲は無視して全体を塗る
        glClearColor(R(color) / 255.0f, G(color) / 255.0f, B(color) / 255.0f, std::clamp(alpha, 0, 255) / 255.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ApplyScissor();
    }
    bool FrameReady() { return true; }
    void Present(bool) {
        if (!Current()) {
            // 裏にいる間は描かない (面ができるまで少し待つ)
            S.Batch.clear();
            sys::Delay(8);
            return;
        }
        Flush();
        if (S.ResizePending) {
            eglQuerySurface(S.Display, S.Surface, EGL_WIDTH, &S.SurfaceW);
            eglQuerySurface(S.Display, S.Surface, EGL_HEIGHT, &S.SurfaceH);
            S.ResizePending = false;
        }
        const int interval = S.VSync ? 1 : 0;
        if (S.SwapInterval != interval) { eglSwapInterval(S.Display, interval); S.SwapInterval = interval; }
        // 画面用テクスチャをウィンドウに縦横比を保って拡大して写す (余白は黒)
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, S.SurfaceW, S.SurfaceH);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (S.Canvas) {
            SetTransform(S.SurfaceW, S.SurfaceH, true);
            float x, y, w, h;
            PresentRect((float)S.SurfaceW, (float)S.SurfaceH, x, y, w, h);
            const Vertex a{ x, y, 0, 0, 0xFFFFFFFFu, 0 }, b{ x + w, y, 1, 0, 0xFFFFFFFFu, 0 };
            const Vertex c{ x + w, y + h, 1, 1, 0xFFFFFFFFu, 0 }, d{ x, y + h, 0, 1, 0xFFFFFFFFu, 0 };
            S.Batch.assign({ a, b, c, a, c, d });
            S.BatchTex = S.Canvas.Tex.get();
            S.BatchPso = PsoOpaque;
            Flush();
        }
        eglSwapBuffers(S.Display, S.Surface);
        S.BatchTex = nullptr;
        BindTarget();
    }

    void SetBlend(Blend mode, int param) { S.Mode = mode; S.Param = std::clamp(param, 0, 255); }
    Blend CurrentBlend() { return S.Mode; }
    int CurrentBlendParam() { return S.Param; }
    void SetClip(int left, int top, int right, int bottom) {
        right = std::max(right, left); bottom = std::max(bottom, top);
        if (S.ClipOn && S.ClipL == left && S.ClipT == top && S.ClipR == right && S.ClipB == bottom) { return; }
        Flush();
        S.ClipOn = true;
        S.ClipL = left; S.ClipT = top; S.ClipR = right; S.ClipB = bottom;
        if (Current()) { ApplyScissor(); }
    }
    void ResetClip() {
        if (!S.ClipOn) { return; }
        Flush();
        S.ClipOn = false;
        if (Current()) { ApplyScissor(); }
    }
    bool GetClip(int& left, int& top, int& right, int& bottom) {
        left = S.ClipL; top = S.ClipT; right = S.ClipR; bottom = S.ClipB;
        return S.ClipOn;
    }
    void SetBright(int r, int g, int b) { S.BrightR = std::clamp(r, 0, 255); S.BrightG = std::clamp(g, 0, 255); S.BrightB = std::clamp(b, 0, 255); }
    void GetBright(int& r, int& g, int& b) { r = S.BrightR; g = S.BrightG; b = S.BrightB; }
    void SetAddColor(int r, int g, int b) { S.AddR = std::clamp(r, 0, 255); S.AddG = std::clamp(g, 0, 255); S.AddB = std::clamp(b, 0, 255); }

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

    Texture LoadTexture(const std::string& path) { return FromImage(DecodeFile(path)); }
    Texture LoadTextureFromMemory(const void* data, size_t size) { return FromImage(DecodeMemory(data, size)); }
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
    bool ImageSize(const std::string& path, int& width, int& height) {
        int n = 0;
        width = height = 0;
        return stbi_info(path.c_str(), &width, &height, &n) != 0;
    }
    std::vector<uint32_t> LoadPixels(const std::string& path, int& width, int& height) {
        Image img = DecodeFile(path);
        width = img.W; height = img.H;
        return std::move(img.Pixels);
    }
    Texture CreateTexture(int width, int height, bool target) { return MakeTexture(width, height, target); }
    void UpdateTexture(const Texture& texture, const void* pixels, int pitch) {
        if (!texture || !pixels || !S.Alive) { return; }
        Flush();
        TextureObject* o = texture.Tex.get();
        if (o->Fbo) {
            // 描画先のテクスチャは RGBA8 で作ってあるので、並べ替えて送る
            const bool keep = S.Bgra;
            S.Bgra = false;
            UploadPixels(o, pixels, pitch, false);
            S.Bgra = keep;
        }
        else { UploadPixels(o, pixels, pitch, false); }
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

    void SetTarget(const Texture* texture) {
        if (texture && (!*texture || !texture->Tex->Fbo)) { return; }
        Flush();
        S.Target = texture;
        if (Current()) { BindTarget(); }
    }
    Image ReadPixels(int x, int y, int w, int h) {
        Image out;
        TextureObject* t = TargetObject();
        if (!Current() || !t) { return out; }
        x = std::clamp(x, 0, t->W); y = std::clamp(y, 0, t->H);
        w = std::clamp(w, 0, t->W - x); h = std::clamp(h, 0, t->H - y);
        if (w <= 0 || h <= 0) { return out; }
        Flush();
        std::vector<uint8_t> rgba((size_t)w * h * 4);
        glBindFramebuffer(GL_FRAMEBUFFER, t->Fbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        out.W = w; out.H = h;
        out.Pixels.resize((size_t)w * h);
        for (size_t i = 0; i < out.Pixels.size(); ++i) {
            const uint8_t* p = rgba.data() + i * 4;
            out.Pixels[i] = ((uint32_t)p[3] << 24) | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
        }
        return out;
    }
    bool ReadPixelsAsync(int x, int y, int w, int h) {
        Image img = ReadPixels(x, y, w, h);
        if (!img) { return false; }
        S.ReadQueue.push_back(std::move(img));
        if (S.ReadQueue.size() > 4) { S.ReadQueue.pop_front(); }
        return true;
    }
    bool TakeReadPixels(Image& out, bool) {
        if (S.ReadQueue.empty()) { return false; }
        out = std::move(S.ReadQueue.front());
        S.ReadQueue.pop_front();
        return true;
    }
    bool SavePng(const std::string& path, int x, int y, int w, int h) {
        const Image img = ReadPixels(x, y, w, h);
        if (!img) { return false; }
        std::vector<uint8_t> rgba((size_t)img.W * img.H * 4);
        for (size_t i = 0; i < img.Pixels.size(); ++i) {
            const uint32_t p = img.Pixels[i];
            rgba[i * 4] = (uint8_t)(p >> 16); rgba[i * 4 + 1] = (uint8_t)(p >> 8); rgba[i * 4 + 2] = (uint8_t)p; rgba[i * 4 + 3] = (uint8_t)(p >> 24);
        }
        return stbi_write_png(path.c_str(), img.W, img.H, 4, rgba.data(), img.W * 4) != 0;
    }
    bool CaptureScreen(Texture& texture, int w, int h) {
        TextureObject* src = TargetObject();
        if (!Current() || !src || w <= 0 || h <= 0) { return false; }
        if (texture.Tex.get() == src) { return true; }
        // 写し先は描画先と同じ RGBA8 で作る (BGRA のテクスチャには glCopyTexSubImage2D で写せない GPU がある)
        if (!texture || texture.Tex->W != w || texture.Tex->H != h || !texture.Tex->Fbo) { texture = MakeTexture(w, h, true); }
        if (!texture) { return false; }
        Flush();
        glBindFramebuffer(GL_FRAMEBUFFER, src->Fbo);
        glBindTexture(GL_TEXTURE_2D, texture.Tex->Tex);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, std::min(w, src->W), std::min(h, src->H));
        BindTarget();
        return true;
    }
}

namespace andr {
    void SurfaceCreated(ANativeWindow* window) {
        using namespace gfx;
        if (S.Display == EGL_NO_DISPLAY) { return; }        // Init の前 (Init が作る)
        DestroySurface();
        if (CreateSurface(window)) { BindTarget(); }
    }
    void SurfaceDestroyed() { gfx::DestroySurface(); }
    void SurfaceResized() { gfx::S.ResizePending = true; }
    void DrawTinted(const gfx::Texture& t, float l, float tp, float r, float b, gfx::Color color, int alpha) {
        using namespace gfx;
        if (!t) { return; }
        TextureObject* o = t.Tex.get();
        if (o->W <= 0 || o->H <= 0) { return; }
        const float xy[8] = { l, tp, r, tp, r, b, l, b };
        const float u0 = t.Src.x / o->W, v0 = t.Src.y / o->H, u1 = (t.Src.x + t.Src.w) / o->W, v1 = (t.Src.y + t.Src.h) / o->H;
        const uint32_t tint = (uint32_t)R(color) | ((uint32_t)G(color) << 8) | ((uint32_t)B(color) << 16) | ((uint32_t)std::clamp(alpha, 0, 255) << 24);
        EmitQuad(o, PsoAlpha, xy, u0, v0, u1, v1, tint, 0);
    }
}
