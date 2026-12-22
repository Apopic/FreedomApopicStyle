// イベント処理・時刻・タッチ・キー・文字入力 (Android: NativeActivity + native_app_glue)。
// タッチとキーは AInputQueue から直接受け取り、指の位置は論理解像度 (スキンの解像度) に直して持つ。
#include "../Sys.hpp"
#include "../Text.hpp"
#include "AndroidInternal.hpp"
#include <android/input.h>
#include <android/keycodes.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <algorithm>
#include <ctime>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace andr {
    namespace {
        android_app* TheApp = nullptr;
        ANativeWindow* CurrentWindow = nullptr;
        const int64_t StartNs = [] { timespec ts{}; clock_gettime(CLOCK_MONOTONIC, &ts); return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec; }();
    }
    android_app* App() { return TheApp; }
    ANativeWindow* Window() { return CurrentWindow; }
    int64_t NowNs() {
        timespec ts{};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    }
    void SetWindowInternal(ANativeWindow* w) { CurrentWindow = w; }
}

namespace sys {
    namespace {
        bool Quit = false;
        bool Focused = true;
        // 指 (id → 論理座標)。押した順に並べる (0 番目が最初に触れた指)
        struct Finger { int32_t Id; float X, Y; };
        std::vector<Finger> Fingers;
        std::vector<TouchDown> Downs;      // 前に TakeTouchDowns を呼んでから新しく触れた指
        float MouseX = 0, MouseY = 0;
        int MouseState = 0;
        float WheelAccum = 0;
        int Wheel = 0;
        bool KeyReturn = false, KeyEscape = false;
        std::mt19937 Random{ std::random_device{}() };

        // ---- 文字入力 (Java の StartInputStringDialog を使う。結果は InputEnd / InputString を見る) ----
        struct TextInput {
            bool Active = false;
            std::string Text;
            size_t MaxBytes = 256;
            bool NumberOnly = false;
            int State = 0;
            int Serial = 0;
            bool DialogOpen = false;
        } Input;
        std::map<int, TextInput> OtherInputs;
        int NextSerial = 0;
        int InputFont = -1;
        TextInput* FindInput(int handle) {
            if (handle == Input.Serial && Input.Active) { return &Input; }
            auto it = OtherInputs.find(handle);
            return it != OtherInputs.end() ? &it->second : nullptr;
        }

        // JNI: 呼ぶたびに今のスレッドをつないで、終わったら切り離す
        struct Jni {
            JNIEnv* Env = nullptr;
            jclass Class = nullptr;
            ANativeActivity* Activity = nullptr;
            bool Attached = false;
            Jni() {
                Activity = andr::App() ? andr::App()->activity : nullptr;
                if (!Activity || !Activity->vm) { return; }
                if (Activity->vm->GetEnv((void**)&Env, JNI_VERSION_1_6) == JNI_EDETACHED) {
                    if (Activity->vm->AttachCurrentThread(&Env, nullptr) != JNI_OK) { Env = nullptr; return; }
                    Attached = true;
                }
                if (Env) { Class = Env->GetObjectClass(Activity->clazz); }
            }
            ~Jni() {
                if (Env) { if (Env->ExceptionCheck()) { Env->ExceptionClear(); } if (Class) { Env->DeleteLocalRef(Class); } }
                if (Attached) { Activity->vm->DetachCurrentThread(); }
            }
        };
        void StartDialog(const std::string& initial) {
            Jni j;
            if (!j.Env || !j.Class) { return; }
            jmethodID m = j.Env->GetMethodID(j.Class, "StartInputStringDialog", "(Ljava/lang/String;Ljava/lang/String;)V");
            if (!m) { return; }
            jstring theme = j.Env->NewStringUTF(""), init = j.Env->NewStringUTF(initial.c_str());
            j.Env->CallVoidMethod(j.Activity->clazz, m, theme, init);
            j.Env->DeleteLocalRef(theme); j.Env->DeleteLocalRef(init);
        }
        // ダイアログの結果を見る (0: 入力中, 1: 決定, 2: キャンセル)
        int PollDialog(std::string& text) {
            Jni j;
            if (!j.Env || !j.Class) { return 2; }
            jfieldID endField = j.Env->GetFieldID(j.Class, "InputEnd", "I");
            if (!endField) { return 2; }
            const int end = j.Env->GetIntField(j.Activity->clazz, endField);
            if (end == 1) {
                jfieldID strField = j.Env->GetFieldID(j.Class, "InputString", "Ljava/lang/String;");
                auto js = strField ? (jstring)j.Env->GetObjectField(j.Activity->clazz, strField) : nullptr;
                if (js) {
                    if (const char* c = j.Env->GetStringUTFChars(js, nullptr)) { text = c; j.Env->ReleaseStringUTFChars(js, c); }
                    j.Env->DeleteLocalRef(js);
                }
            }
            return end;
        }

        // 窓の座標 → 論理座標
        void ToLogical(float wx, float wy, float& lx, float& ly) { gfx::WindowToLogical(wx, wy, lx, ly); }

        int32_t OnInput(android_app*, AInputEvent* event) {
            const int32_t type = AInputEvent_getType(event);
            if (type == AINPUT_EVENT_TYPE_MOTION) {
                const int32_t source = AInputEvent_getSource(event);
                const int32_t action = AMotionEvent_getAction(event);
                const int32_t masked = action & AMOTION_EVENT_ACTION_MASK;
                // マウス (Chromebook・外付け)
                if ((source & AINPUT_SOURCE_MOUSE) == AINPUT_SOURCE_MOUSE) {
                    ToLogical(AMotionEvent_getX(event, 0), AMotionEvent_getY(event, 0), MouseX, MouseY);
                    const int32_t buttons = AMotionEvent_getButtonState(event);
                    MouseState = ((buttons & AMOTION_EVENT_BUTTON_PRIMARY) ? MouseLeft : 0) | ((buttons & AMOTION_EVENT_BUTTON_SECONDARY) ? MouseRight : 0)
                        | ((buttons & AMOTION_EVENT_BUTTON_TERTIARY) ? MouseMiddle : 0);
                    if (masked == AMOTION_EVENT_ACTION_SCROLL) { WheelAccum += AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_VSCROLL, 0); }
                    return 1;
                }
                const size_t index = (size_t)((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
                auto down = [&](size_t i) {
                    float x = 0, y = 0;
                    ToLogical(AMotionEvent_getX(event, i), AMotionEvent_getY(event, i), x, y);
                    if (Downs.size() < 64) { Downs.push_back({ (int)x, (int)y, AMotionEvent_getPointerId(event, i), AMotionEvent_getEventTime(event) }); }
                };
                auto update = [&](size_t i) {
                    const int32_t id = AMotionEvent_getPointerId(event, i);
                    float x = 0, y = 0;
                    ToLogical(AMotionEvent_getX(event, i), AMotionEvent_getY(event, i), x, y);
                    auto it = std::ranges::find(Fingers, id, &Finger::Id);
                    if (it == Fingers.end()) { Fingers.push_back({ id, x, y }); }
                    else { it->X = x; it->Y = y; }
                };
                switch (masked) {
                case AMOTION_EVENT_ACTION_DOWN:
                    Fingers.clear();
                    update(0);
                    down(0);
                    break;
                case AMOTION_EVENT_ACTION_POINTER_DOWN:
                    update(index);
                    down(index);
                    break;
                case AMOTION_EVENT_ACTION_MOVE:
                    for (size_t i = 0; i < AMotionEvent_getPointerCount(event); ++i) { update(i); }
                    break;
                case AMOTION_EVENT_ACTION_POINTER_UP: {
                    const int32_t id = AMotionEvent_getPointerId(event, index);
                    std::erase_if(Fingers, [&](const Finger& f) { return f.Id == id; });
                    break;
                }
                case AMOTION_EVENT_ACTION_UP:
                case AMOTION_EVENT_ACTION_CANCEL:
                    Fingers.clear();
                    break;
                default: break;
                }
                return 1;
            }
            if (type == AINPUT_EVENT_TYPE_KEY) {
                const int32_t code = AKeyEvent_getKeyCode(event);
                const bool down = AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_DOWN;
                switch (code) {
                case AKEYCODE_ENTER: case AKEYCODE_NUMPAD_ENTER: case AKEYCODE_DPAD_CENTER: KeyReturn = down; return 1;
                case AKEYCODE_BACK: case AKEYCODE_ESCAPE: KeyEscape = down; return 1;     // 戻るボタンでアプリを終わらせない (ゲームの「戻る」にする)
                default: return 0;
                }
            }
            return 0;
        }

        void OnCommand(android_app* app, int32_t cmd) {
            switch (cmd) {
            case APP_CMD_INIT_WINDOW:
                andr::SetWindowInternal(app->window);
                if (app->window) { andr::SurfaceCreated(app->window); }
                break;
            case APP_CMD_TERM_WINDOW:
                andr::SurfaceDestroyed();
                andr::SetWindowInternal(nullptr);
                break;
            case APP_CMD_WINDOW_RESIZED:
            case APP_CMD_CONFIG_CHANGED:
            case APP_CMD_CONTENT_RECT_CHANGED:
                andr::SurfaceResized();
                break;
            case APP_CMD_GAINED_FOCUS: Focused = true; break;
            case APP_CMD_LOST_FOCUS:
                Focused = false;
                Fingers.clear();
                KeyReturn = KeyEscape = false;
                break;
            case APP_CMD_DESTROY: Quit = true; break;
            default: break;
            }
        }
    }
}

namespace andr {
    void SetWindowInternal(ANativeWindow* w);
    void Attach(android_app* app) {
        TheApp = app;
        app->onAppCmd = &sys::OnCommand;
        app->onInputEvent = &sys::OnInput;
    }
    bool WaitForWindow() {
        while (!sys::Quit && !CurrentWindow) {
            int events = 0;
            android_poll_source* source = nullptr;
            if (ALooper_pollOnce(100, nullptr, &events, (void**)&source) >= 0 && source) { source->process(TheApp, source); }
            if (TheApp && TheApp->destroyRequested) { sys::Quit = true; }
        }
        return !sys::Quit && CurrentWindow;
    }
}

namespace sys {
    void InputTaken() {}
    bool PumpEvents(InputOrder) {
        Wheel = 0;
        android_app* app = andr::App();
        if (!app) { return !Quit; }
        // ウィンドウが無い (アプリが裏にある) 間は待って電池を使わない
        const int timeout = andr::Window() ? 0 : 50;
        int events = 0;
        android_poll_source* source = nullptr;
        while (ALooper_pollOnce(timeout, nullptr, &events, (void**)&source) >= 0) {
            if (source) { source->process(app, source); }
            if (app->destroyRequested) { Quit = true; break; }
            if (andr::Window()) { break; }       // 窓があれば溜まったイベントを処理したら戻る (下の 0 秒の待ちで続ける)
        }
        // 窓がある時は溜まっている分を全部処理する
        while (andr::Window() && ALooper_pollOnce(0, nullptr, &events, (void**)&source) >= 0) {
            if (source) { source->process(app, source); }
            if (app->destroyRequested) { Quit = true; break; }
        }
        Wheel = (int)WheelAccum;
        WheelAccum -= (float)Wheel;
        // 文字入力のダイアログの結果
        if (Input.Active && Input.DialogOpen && Input.State == 0) {
            std::string text;
            const int end = PollDialog(text);
            if (end == 1) {
                if (Input.NumberOnly) { std::erase_if(text, [](char c) { return !(std::isdigit((unsigned char)c) || c == '.' || c == '-' || c == '/' || c == ':'); }); }
                Input.Text = text.substr(0, Input.MaxBytes);
                Input.State = 1;
                Input.DialogOpen = false;
            }
            else if (end == 2) { Input.State = 2; Input.DialogOpen = false; }
        }
        return !Quit;
    }
    bool QuitRequested() { return Quit; }
    void RequestQuit() {
        Quit = true;
        if (andr::App()) { ANativeActivity_finish(andr::App()->activity); }
    }

    uint64_t Ticks() { return (uint64_t)((andr::NowNs() - andr::StartNs) / 1000000); }
    int64_t TicksUs() { return (andr::NowNs() - andr::StartNs) / 1000; }
    int Rand(int max) { return max <= 0 ? 0 : std::uniform_int_distribution<int>(0, max)(Random); }
    void Delay(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(std::max(ms, 0))); }

    void MousePos(int& x, int& y) { x = (int)MouseX; y = (int)MouseY; }
    int MouseButtons() { return MouseState; }
    void SetMouseFromMessagesOnly(bool) {}
    int TakeWheel() { const int w = Wheel; Wheel = 0; return w; }
    void ShowCursor(bool) {}

    int TouchCount() { return (int)Fingers.size(); }
    bool GetTouch(int index, Touch& out) {
        if (index < 0 || index >= (int)Fingers.size()) { return false; }
        out.X = (int)Fingers[(size_t)index].X;
        out.Y = (int)Fingers[(size_t)index].Y;
        out.Id = Fingers[(size_t)index].Id;
        return true;
    }

    int BeginTextInput(const std::string& initial, size_t maxBytes, bool numberOnly) {
        if (Input.Active) { OtherInputs[Input.Serial] = Input; }
        Input = TextInput{};
        Input.Active = true;
        Input.Text = initial.substr(0, maxBytes);
        Input.MaxBytes = maxBytes;
        Input.NumberOnly = numberOnly;
        Input.Serial = ++NextSerial;
        StartDialog(Input.Text);
        Input.DialogOpen = true;
        return Input.Serial;
    }
    void SetActiveTextInput(int handle) {
        if (handle == Input.Serial && Input.Active) { return; }
        auto it = OtherInputs.find(handle);
        if (it == OtherInputs.end()) { return; }
        if (Input.Active) { OtherInputs[Input.Serial] = Input; }
        Input = it->second;
        OtherInputs.erase(handle);
        if (Input.State == 0 && !Input.DialogOpen) { StartDialog(Input.Text); Input.DialogOpen = true; }
    }
    void EndTextInput(int handle) {
        if (OtherInputs.erase(handle)) { return; }
        if (handle != Input.Serial || !Input.Active) { return; }
        Input.Active = false;
    }
    int TextInputState(int handle) { const TextInput* in = FindInput(handle); return in ? in->State : 2; }
    std::string TextInputString(int handle) { const TextInput* in = FindInput(handle); return in ? in->Text : std::string(); }
    void SetTextInputString(int handle, const std::string& text) {
        if (TextInput* in = FindInput(handle)) { in->Text = text.substr(0, in->MaxBytes); }
    }
    void SetTextInputFont(int font) { InputFont = font; }
    void DrawTextInput(int handle, float x, float y, gfx::Color color, gfx::Color) {
        if (!txt::IsValid(InputFont)) { return; }
        if (const TextInput* in = FindInput(handle)) { txt::Draw(InputFont, x, y, in->Text, color); }
    }

    bool KeyDown(Key key) { return key == Key::Return ? KeyReturn : KeyEscape; }
    void SetDropEnabled(bool) {}
    std::vector<std::string> TakeDroppedFiles() { return {}; }
    size_t DroppedFileCount() { return 0; }
    void SetClipboard(const std::string&) {}

    void* NativeWindow() { return nullptr; }
    void SetMessageHandler(MessageHandler) {}

    ANativeActivity* NativeActivity() { return andr::App() ? andr::App()->activity : nullptr; }
    int64_t MonotonicNs() { return andr::NowNs(); }
    int TakeTouchDowns(TouchDown* out, int max) {
        const int n = std::min((int)Downs.size(), std::max(max, 0));
        for (int i = 0; i < n; ++i) { out[i] = Downs[(size_t)i]; }
        Downs.clear();
        return n;
    }
}
