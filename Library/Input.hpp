#pragma once
#include "../Platform/Sys.hpp"
#include "RawInputQueue.hpp"
#include "Gamepad.hpp"
#include <chrono>
#include <cstdint>
#ifndef __ANDROID__
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "libarrier/timer.hpp"
#include <vector>
#include <initializer_list>
#include <algorithm>
#include <atomic>
#include <future>
#include <mutex>
#include <thread>

#ifndef __ANDROID__
#include <dwmapi.h>
#include <hidsdi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "hid.lib")

inline bool ApplyDarkWindowMode(HWND window) {
    const BOOL dark = TRUE;
    HRESULT result = DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    if (FAILED(result)) { result = DwmSetWindowAttribute(window, 19, &dark, sizeof(dark)); }
    return SUCCEEDED(result);
}
inline LRESULT CaptionHitTest(HWND window, POINT point) {
    // DWM may report only the glyph area. Use the native button rectangles for
    // the entire visible hit area, including their padding and DPI scaling.
    TITLEBARINFOEX titlebar{};
    titlebar.cbSize = sizeof(titlebar);
    SendMessageW(window, WM_GETTITLEBARINFOEX, 0, (LPARAM)&titlebar);
    for (const auto& button : {std::pair{2, HTMINBUTTON}, std::pair{3, HTMAXBUTTON}, std::pair{5, HTCLOSE}}) {
        if (!(titlebar.rgstate[button.first] & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_UNAVAILABLE | STATE_SYSTEM_OFFSCREEN))
            && PtInRect(&titlebar.rgrect[button.first], point)) { return button.second; }
    }
    LRESULT hit = 0;
    const LPARAM position = MAKELPARAM((short)point.x, (short)point.y);
    if (DwmDefWindowProc(window, WM_NCHITTEST, 0, position, &hit)) { return hit; }
    return DefWindowProc(window, WM_NCHITTEST, 0, position);
}

inline byte __gotkeyboardinput[256]{};
inline unsigned __keypressserial[256]{};    // 押した回数 (押し続けている間のくり返しは数えない)。押し直したことを Input が知るため

// ウィンドウの操作で Windows がモーダルループ (操作が終わるまで戻ってこない処理) に入ると、
// ゲームのループ・描画・入力・オンラインの通信処理が止まってしまう。次の操作は自前で処理してループを止めない:
//   タイトルバーのドラッグ (ウィンドウの移動) / 閉じる・最小化・最大化ボタン /
//   システムメニュー (タイトルバーの右クリック・アイコンのクリック・Alt+Space) / Alt・F10 キーのメニュー
struct WindowDragState {
    bool Active = false;    // タイトルバーをドラッグ中
    POINT Start{};          // ドラッグ開始時のカーソル位置 (スクリーン座標)
    RECT Rect{};            // ドラッグ開始時のウィンドウ位置
    WPARAM Button = 0;      // 押している最中のタイトルバーのボタン (HTCLOSE など。0 = なし)
};
inline WindowDragState __windowdrag;
inline bool IsWindowDragging() { return __windowdrag.Active || __windowdrag.Button != 0; }

inline void EndWindowDrag(HWND hWnd) {
    if (!__windowdrag.Active && __windowdrag.Button == 0) { return; }
    __windowdrag.Active = false;
    __windowdrag.Button = 0;
    if (GetCapture() == hWnd) { ReleaseCapture(); }
}
inline bool IsPrimaryButtonDown() {
    return (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0;
}
// 離した位置がまだ同じボタンの上なら、そのボタンの操作を行う (既定の処理と同じ動き)
inline void FinishCaptionButton(HWND hWnd, WPARAM button, POINT released) {
    const LRESULT hit = CaptionHitTest(hWnd, released);
    if ((WPARAM)hit != button) { return; }
    switch (button) {
    case HTCLOSE: PostMessage(hWnd, WM_SYSCOMMAND, SC_CLOSE, 0); break;
    case HTMINBUTTON: PostMessage(hWnd, WM_SYSCOMMAND, SC_MINIMIZE, 0); break;
    case HTMAXBUTTON: PostMessage(hWnd, WM_SYSCOMMAND, IsZoomed(hWnd) ? SC_RESTORE : SC_MAXIMIZE, 0); break;
    default: break;
    }
}

// ボタンを離した通知の座標で確定する。移動やキャプチャの解除はクリックとみなさない。
inline void ReleaseCaptionButton(HWND hWnd, POINT released) {
    const WPARAM button = __windowdrag.Button;
    if (button == 0) { return; }
    __windowdrag.Button = 0;
    if (GetCapture() == hWnd) { ReleaseCapture(); }
    FinishCaptionButton(hWnd, button, released);
}

// WndProc が「処理済み」(SDL・Windows の既定の処理を行わせない) にした通知か
inline bool __wndprochandled = false;
inline void SetUseHookWinProcReturnValue(int handled) { __wndprochandled = handled != 0; }

inline LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 前の通知で設定した「処理済み」を次の通知へ持ち越さない。
    SetUseHookWinProcReturnValue(FALSE);
    auto Handled = [] {
        SetUseHookWinProcReturnValue(TRUE);     // DxLib・Windows の既定の処理 (モーダルループ) を行わせない
        return (LRESULT)0;
    };
    switch (msg) {
    case WM_MOUSEACTIVATE:
        if (LOWORD(lParam) == HTCLOSE || LOWORD(lParam) == HTMINBUTTON || LOWORD(lParam) == HTMAXBUTTON || LOWORD(lParam) == HTCAPTION) {
            SetUseHookWinProcReturnValue(TRUE);
            return MA_ACTIVATE;    // 非アクティブなウィンドウの最初の押下を捨てない。
        }
        break;
    case WM_NCHITTEST: {
        // 枠のサイズ変更 (モーダルループに入る) を無効にする: 枠の上は普通の枠として扱う
        const POINT point{ (short)LOWORD(lParam), (short)HIWORD(lParam) };
        const LRESULT hit = CaptionHitTest(hWnd, point);
        if (hit >= HTLEFT && hit <= HTBOTTOMRIGHT) {
            SetUseHookWinProcReturnValue(TRUE);
            return HTBORDER;
        }
        SetUseHookWinProcReturnValue(TRUE);
        return hit;
    }
    case WM_NCLBUTTONDBLCLK:    // 連続クリックの2回目もボタンの押下として受け取る。
    case WM_NCLBUTTONDOWN:
        if (msg == WM_NCLBUTTONDOWN && wParam == HTCAPTION && !IsZoomed(hWnd) && GetCursorPos(&__windowdrag.Start) && GetWindowRect(hWnd, &__windowdrag.Rect)) {
            __windowdrag.Active = true;
            if (GetForegroundWindow() != hWnd) { SetForegroundWindow(hWnd); }
            SetCapture(hWnd);
            return Handled();
        }
        if (wParam == HTCLOSE || wParam == HTMINBUTTON || wParam == HTMAXBUTTON) {
            if (GetForegroundWindow() != hWnd) { SetForegroundWindow(hWnd); }
            __windowdrag.Button = wParam;           // 離した時に処理する
            SetCapture(hWnd);
            return Handled();
        }
        if (wParam == HTSYSMENU) {
            return Handled();                       // アイコンのクリックでシステムメニューを開かない
        }
        break;
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
        if (wParam == HTCAPTION || wParam == HTSYSMENU) {
            return Handled();                       // タイトルバーの右クリックでシステムメニューを開かない
        }
        break;
    case WM_SYSCOMMAND:
        switch (wParam & 0xFFF0) {
        case SC_KEYMENU:        // Alt・F10・Alt+Space のメニュー
        case SC_MOUSEMENU:
        case SC_MOVE:           // キーボードでの移動・サイズ変更 (どちらもモーダルループに入る)
        case SC_SIZE:
            return Handled();
        default:
            break;
        }
        break;
    case WM_MOUSEMOVE:
        if (__windowdrag.Active) {
            POINT p{};
            if (!IsPrimaryButtonDown()) {
                EndWindowDrag(hWnd);    // ボタンを離した通知を取りこぼした場合
            }
            else if (GetCursorPos(&p)) {
                SetWindowPos(hWnd, nullptr,
                    __windowdrag.Rect.left + (p.x - __windowdrag.Start.x),
                    __windowdrag.Rect.top + (p.y - __windowdrag.Start.y),
                    0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return Handled();
        }
        if (__windowdrag.Button != 0) {
            return Handled();
        }
        break;
    case WM_NCMOUSEMOVE:
    case WM_NCMOUSELEAVE: {
        LRESULT result = 0;
        DwmDefWindowProc(hWnd, msg, wParam, lParam, &result);
        break;
    }
    case WM_NCLBUTTONUP:
    case WM_LBUTTONUP:
        if (__windowdrag.Button != 0) {
            POINT released{ (short)LOWORD(lParam), (short)HIWORD(lParam) };
            if (msg == WM_LBUTTONUP) { ClientToScreen(hWnd, &released); }
            ReleaseCaptionButton(hWnd, released);
            return Handled();
        }
        if (__windowdrag.Active) {
            EndWindowDrag(hWnd);
            return Handled();                       // ドラッグの終わりをゲーム内のクリックとして扱わない
        }
        break;
    case WM_CAPTURECHANGED:
        if ((HWND)lParam != hWnd) {
            __windowdrag.Active = false;
            __windowdrag.Button = 0;
        }
        break;
    case WM_CANCELMODE:
        EndWindowDrag(hWnd);
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (__gotkeyboardinput[wParam & 0xFF] == 0) { ++__keypressserial[wParam & 0xFF]; }
        __gotkeyboardinput[wParam & 0xFF] = 1;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        __gotkeyboardinput[wParam & 0xFF] = 0;
        break;
    case WM_KILLFOCUS:
        // フォーカスを失うと WM_KEYUP が届かず押しっぱなしになるため全解除
        std::fill(std::begin(__gotkeyboardinput), std::end(__gotkeyboardinput), byte{ 0 });
        EndWindowDrag(hWnd);
        break;
    }

    return 0;
}

// 演奏判定用の低遅延キー入力。
// 専用スレッドで Raw Input を受け取り、押下時刻を QueryPerformanceCounter で記録する。
// ゲームパッド・太鼓コントローラー (HID) のボタンも、キーと同じイベントにして渡す (番号は Gamepad.hpp)。
// メインループが描画や ScreenFlip の VSync 待ちで止まっていても、押した瞬間の時刻で判定できる。
class RawKeyboard {
public:
    struct Event {
        uint8_t VKey;
        bool Down;
        int64_t Time;   // QueryPerformanceCounter の値
    };

    static RawKeyboard& GetInstance() {
        static RawKeyboard instance;
        return instance;
    }

    RawKeyboard(const RawKeyboard&) = delete;
    RawKeyboard& operator=(const RawKeyboard&) = delete;

    // ForegroundWindow: このウィンドウがアクティブな時だけ入力を受け付ける
    bool Start(HWND ForegroundWindow) {
        if (m_Thread.joinable()) {
            return m_Active;
        }
        m_Foreground = ForegroundWindow;
        std::promise<bool> ready;
        auto result = ready.get_future();
        // スレッドの中の例外で終了しないよう受け止める (準備の知らせが届かなければ使えないものとして扱う)
        try {
            m_Thread = std::thread([this, p = std::move(ready)]() mutable { try { ThreadMain(std::move(p)); } catch (...) {} });
            m_Active = result.get();
        }
        catch (...) { m_Active = false; }
        if (!m_Active && m_Thread.joinable()) {
            m_Thread.join();
        }
        return m_Active;
    }
    void Stop() {
        if (!m_Thread.joinable()) {
            return;
        }
        if (HWND hwnd = m_Window.load()) {
            PostMessage(hwnd, WM_CLOSE, 0, 0);
        }
        m_Thread.join();
        m_Active = false;
    }
    bool IsActive() const { return m_Active; }

    // 前回呼び出し以降のイベントを取り出す (out は上書き)
    void Drain(std::vector<Event>& out) {
        m_Events.Drain(out);
    }

    static int64_t Now() {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }
    static int64_t MsToTicks(double ms) {
        static const double freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart; }();
        return (int64_t)(ms * freq / 1000.0);
    }
    // Raw Input の受け取りを登録し直す (同じプロセスの別のウィンドウ (DxLib の DirectInput など) に登録を奪われた時)
    void Reregister() {
        if (HWND hwnd = m_Window.load()) { PostMessage(hwnd, ReregisterMessage, 0, 0); }
    }
    // ゲームパッドで今押しているボタン (gamepad::Bit の並び)。メニューの操作用
    uint32_t PadMask() const { return m_PadMask.load(std::memory_order_relaxed); }
    static double TicksToMs(int64_t ticks) {
        static const double freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart; }();
        return ticks * 1000.0 / freq;
    }

private:
    RawKeyboard() = default;
    ~RawKeyboard() { Stop(); }

    void ThreadMain(std::promise<bool> ready) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

        WNDCLASSEXA wc{ sizeof(WNDCLASSEXA) };
        wc.lpfnWndProc = &RawKeyboard::WndProcStatic;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "FASRawKeyboard";
        RegisterClassExA(&wc);

        HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
        if (hwnd == nullptr) {
            ready.set_value(false);
            return;
        }
        if (!Register(hwnd)) {
            DestroyWindow(hwnd);
            ready.set_value(false);
            return;
        }
        m_Window = hwnd;
        ready.set_value(true);

        MSG msg;
        while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
            DispatchMessageA(&msg);
        }
        m_Window = nullptr;
    }

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            auto cs = reinterpret_cast<CREATESTRUCTA*>(lParam);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        auto self = reinterpret_cast<RawKeyboard*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
        switch (msg) {
        case ReregisterMessage:
            Register(hwnd);
            return 0;
        case WM_INPUT:
            if (self) { self->OnInput(reinterpret_cast<HRAWINPUT>(lParam)); }
            break;
        case WM_INPUT_DEVICE_CHANGE:
            if (self && wParam == GIDC_REMOVAL) { self->OnPadRemoved(reinterpret_cast<HANDLE>(lParam)); }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    }

    static constexpr UINT ReregisterMessage = WM_APP + 1;
    static bool Register(HWND hwnd) {
        RAWINPUTDEVICE rid{ 0x01, 0x06, RIDEV_INPUTSINK, hwnd };   // Generic Desktop / Keyboard
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid)) == FALSE) { return false; }
        // ジョイスティック・ゲームパッド。登録できなくてもキーボードは使う
        RAWINPUTDEVICE pads[2] = { { 0x01, 0x04, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, hwnd }, { 0x01, 0x05, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, hwnd } };
        RegisterRawInputDevices(pads, 2, sizeof(pads[0]));
        return true;
    }

    // ---- ゲームパッド (HID) ----
    struct PadDevice {
        std::vector<BYTE> Preparsed;
        bool Ok = false;
        bool HasHat = false, HasZ = false;
        LONG HatMin = 0, HatMax = 0, ZMin = 0, ZMax = 0;
        USHORT ZBits = 0;
        ULONG MaxButtons = 0;
        std::vector<USAGE> Usages;
    };

    PadDevice& PadOf(HANDLE handle) {
        const auto found = m_Pads.find(handle);
        if (found != m_Pads.end()) { return found->second; }
        PadDevice& pad = m_Pads[handle];
        UINT size = 0;
        if (GetRawInputDeviceInfoW(handle, RIDI_PREPARSEDDATA, nullptr, &size) != 0 || size == 0) { return pad; }
        pad.Preparsed.resize(size);
        if (GetRawInputDeviceInfoW(handle, RIDI_PREPARSEDDATA, pad.Preparsed.data(), &size) == (UINT)-1) { return pad; }
        const auto data = reinterpret_cast<PHIDP_PREPARSED_DATA>(pad.Preparsed.data());
        HIDP_CAPS caps{};
        if (HidP_GetCaps(data, &caps) != HIDP_STATUS_SUCCESS) { return pad; }
        pad.MaxButtons = HidP_MaxUsageListLength(HidP_Input, HID_USAGE_PAGE_BUTTON, data);
        pad.Usages.resize(pad.MaxButtons);
        std::vector<HIDP_VALUE_CAPS> values(caps.NumberInputValueCaps);
        USHORT count = caps.NumberInputValueCaps;
        if (count > 0 && HidP_GetValueCaps(HidP_Input, values.data(), &count, data) == HIDP_STATUS_SUCCESS) {
            for (USHORT i = 0; i < count; ++i) {
                const auto& v = values[i];
                if (v.UsagePage != HID_USAGE_PAGE_GENERIC) { continue; }
                auto covers = [&](USAGE usage) { return v.IsRange ? v.Range.UsageMin <= usage && usage <= v.Range.UsageMax : v.NotRange.Usage == usage; };
                // 最大値が符号付きで読まれて負になる機器があるので、その時はビット数から決める
                const LONG min = v.LogicalMin, max = v.LogicalMax > v.LogicalMin ? v.LogicalMax : (v.BitSize > 0 && v.BitSize < 31 ? (1L << v.BitSize) - 1 : v.LogicalMax);
                if (covers(HID_USAGE_GENERIC_HATSWITCH)) { pad.HasHat = true; pad.HatMin = min; pad.HatMax = max; }
                if (covers(HID_USAGE_GENERIC_Z)) { pad.HasZ = true; pad.ZMin = min; pad.ZMax = max; pad.ZBits = v.BitSize; }
            }
        }
        pad.Ok = true;
        return pad;
    }

    void PushPad(const std::vector<gamepad::Change>& changes, int64_t time) {
        m_PadMask.store(m_PadState.Merged(), std::memory_order_relaxed);
        for (const auto& change : changes) { m_Events.Push({ static_cast<uint8_t>(change.Code), change.Down, time }); }
    }

    void OnPadRemoved(HANDLE handle) {
        std::vector<gamepad::Change> changes;
        m_PadState.Remove(reinterpret_cast<uintptr_t>(handle), changes);
        m_Pads.erase(handle);
        PushPad(changes, Now());
    }

    void OnPadInput(const RAWINPUT& raw, int64_t time) {
        std::vector<gamepad::Change> changes;
        if (m_Foreground != nullptr && GetForegroundWindow() != m_Foreground) {
            m_PadState.Clear(changes);
            m_PadMask.store(0, std::memory_order_relaxed);
            return;
        }
        PadDevice& pad = PadOf(raw.header.hDevice);
        if (!pad.Ok) { return; }
        const auto data = reinterpret_cast<PHIDP_PREPARSED_DATA>(pad.Preparsed.data());
        const auto device = reinterpret_cast<uintptr_t>(raw.header.hDevice);
        const auto& hid = raw.data.hid;
        for (DWORD n = 0; n < hid.dwCount; ++n) {
            const auto report = reinterpret_cast<PCHAR>(const_cast<BYTE*>(hid.bRawData) + (size_t)n * hid.dwSizeHid);
            const uint32_t before = m_PadState.Of(device);
            uint32_t mask = before;
            // 報告の種類が違う (ボタンの入っていない報告など) 時は、その分の状態を変えない
            ULONG length = pad.MaxButtons;
            if (pad.MaxButtons > 0 && HidP_GetUsages(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, pad.Usages.data(), &length, data, report, hid.dwSizeHid) == HIDP_STATUS_SUCCESS) {
                mask &= ~((1u << gamepad::ButtonCount) - 1);
                for (ULONG i = 0; i < length; ++i) { mask |= gamepad::ButtonMask(pad.Usages[i]); }
            }
            ULONG value = 0;
            if (pad.HasHat && HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_HATSWITCH, &value, data, report, hid.dwSizeHid) == HIDP_STATUS_SUCCESS) {
                const uint32_t hat = gamepad::Bit(gamepad::HatUp) | gamepad::Bit(gamepad::HatDown) | gamepad::Bit(gamepad::HatLeft) | gamepad::Bit(gamepad::HatRight);
                mask = (mask & ~hat) | gamepad::HatMask((LONG)value - pad.HatMin, pad.HatMax - pad.HatMin + 1);
            }
            if (pad.HasZ && HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, HID_USAGE_GENERIC_Z, &value, data, report, hid.dwSizeHid) == HIDP_STATUS_SUCCESS) {
                // 符号付きの軸は、ビット数に合わせて符号を広げる
                LONG z = (LONG)value;
                if (pad.ZMin < 0 && pad.ZBits > 0 && pad.ZBits < 32 && (value & (1u << (pad.ZBits - 1)))) { z = (LONG)(value | ~((1u << pad.ZBits) - 1)); }
                const uint32_t axis = gamepad::Bit(gamepad::AxisMinus) | gamepad::Bit(gamepad::AxisPlus);
                mask = (mask & ~axis) | gamepad::AxisMask(z, pad.ZMin, pad.ZMax, before);
            }
            m_PadState.Update(device, mask, changes);
        }
        PushPad(changes, time);
    }

    void OnInput(HRAWINPUT handle) {
        const int64_t time = Now();

        // ゲームパッドの報告は機器ごとに長さが違うので、先に長さを聞く
        UINT size = 0;
        if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) {
            return;
        }
        m_InputBuffer.resize(std::max<size_t>(size, sizeof(RAWINPUT)));
        if (GetRawInputData(handle, RID_INPUT, m_InputBuffer.data(), &size, sizeof(RAWINPUTHEADER)) == (UINT)-1) {
            return;
        }
        const RAWINPUT& raw = *reinterpret_cast<const RAWINPUT*>(m_InputBuffer.data());
        if (raw.header.dwType == RIM_TYPEHID) {
            OnPadInput(raw, time);
            return;
        }
        if (raw.header.dwType != RIM_TYPEKEYBOARD) {
            return;
        }
        const USHORT vkey = raw.data.keyboard.VKey;
        if (vkey == 0 || vkey >= 255) {
            return;
        }

        // 非アクティブ時の入力は無視し、押下状態もリセットする
        if (m_Foreground != nullptr && GetForegroundWindow() != m_Foreground) {
            std::fill(std::begin(m_KeyDown), std::end(m_KeyDown), false);
            return;
        }

        const bool down = (raw.data.keyboard.Flags & RI_KEY_BREAK) == 0;
        if (m_KeyDown[vkey] == down) {
            return;     // キーリピートは除外
        }
        m_KeyDown[vkey] = down;

        m_Events.Push({ static_cast<uint8_t>(vkey), down, time });
    }

    std::thread m_Thread;
    std::atomic<HWND> m_Window = nullptr;
    HWND m_Foreground = nullptr;
    std::atomic_bool m_Active = false;
    bool m_KeyDown[256]{};          // 入力スレッド専用
    std::vector<BYTE> m_InputBuffer;                // 入力スレッド専用
    std::map<HANDLE, PadDevice> m_Pads;             // 入力スレッド専用
    gamepad::State m_PadState;                      // 入力スレッド専用
    std::atomic<uint32_t> m_PadMask = 0;
    RawInputQueue<Event> m_Events;
};

enum class KeyState {
    Null,
    Down,
    Hold,
    Up,
    Release
};

class Input {

    byte* __KeyBoardInput = __gotkeyboardinput;
    KeyState __KeyBoardState[256]{};
    unsigned SeenSerial[256]{};                                 // 最後に見た押した回数
    std::chrono::steady_clock::time_point HoldNext[256]{};      // 長押しで次に働く時刻 (キーごと。0 = まだ計っていない)

    Input() {
        // SDL のウィンドウの通知を先に受け取る (処理済みにした通知は SDL に渡さない)
        sys::SetMessageHandler([](void* hwnd, unsigned msg, uintptr_t wp, intptr_t lp, bool& handled) -> intptr_t {
            const LRESULT result = WndProc((HWND)hwnd, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
            handled = __wndprochandled;
            return (intptr_t)result;
        });
    }
    ~Input() = default;


public:

    static Input& GetInstance() {
        static Input Instance;
        return Instance;
    }


    template<typename Func>
    void HitKeyProcess(int keycode, KeyState state, const Func& func, double holdprocinterval = -1) {
        if (keycode < 0 || keycode >= 256) {
            return;
        }

        KeyState& keystate = __KeyBoardState[keycode];

        if (__KeyBoardInput[keycode]) {
            // 離したことを見ないうちに押し直した (Ctrl+S の後に Ctrl を先に離した時など、このキーを毎回は見ていない): 新しく押したものとして扱う
            if (SeenSerial[keycode] != __keypressserial[keycode]) {
                SeenSerial[keycode] = __keypressserial[keycode];
                keystate = KeyState::Release;
            }
            if (keystate == KeyState::Down) {
                keystate = KeyState::Hold;
                HoldNext[keycode] = {};
            }
            else if (keystate != KeyState::Hold) {
                keystate = KeyState::Down;
            }
        }
        else {
            switch (keystate) {
            case KeyState::Down:
                keystate = KeyState::Up;
                break;
            case KeyState::Hold:
                keystate = KeyState::Up;
                break;
            case KeyState::Up:
                keystate = KeyState::Release;
                break;
            default:
                break;
            }
        }

        if (keystate == KeyState::Hold && holdprocinterval != -1) {
            // 最初は 0.5 秒、その後は holdprocinterval ごと
            using Clock = std::chrono::steady_clock;
            const auto after = [](double seconds) { return Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds)); };
            auto& next = HoldNext[keycode];
            if (next == Clock::time_point{}) { next = after(0.5); return; }
            if (Clock::now() < next) { return; }
            next = after(holdprocinterval);
        }
        else if (keystate != state) {
            return;
        }

        func();
    }

    // 文字入力などでキー処理を止めていた後に呼ぶ。今押されているキーは「押し続け」扱いにして、
    // 確定に使った Enter などが次のフレームで「押した瞬間」として誤動作しないようにする
    void ResyncKeys() {
        for (int key = 0; key < 256; ++key) {
            __KeyBoardState[key] = __KeyBoardInput[key] ? KeyState::Hold : KeyState::Release;
            SeenSerial[key] = __keypressserial[key];
            HoldNext[key] = {};
        }
    }

    template<typename Func>
    void HitKeyesProcess(const std::vector<int>& keycodearray, KeyState state, const Func& func, double holdprocinterval = -1) {
        for (int keycode : keycodearray) {
            HitKeyProcess(keycode, state, func, holdprocinterval);
        }
    }
    // { VK_UP, VK_LEFT } などの固定キーは、毎回 vector を確保せず処理する。
    template<typename Func>
    void HitKeyesProcess(std::initializer_list<int> keys, KeyState state, const Func& func, double holdprocinterval = -1) {
        for (int key : keys) { HitKeyProcess(key, state, func, holdprocinterval); }
    }

    int GetMouseWheel() { return sys::TakeWheel(); }
};

#else

class Input {

    Input() = default;

public:

    static Input& GetInstance() {
        static Input Instance;
        return Instance;
    }

};

#endif
