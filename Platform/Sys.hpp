#pragma once
// イベント処理・時刻・乱数・マウス・タッチ・文字入力 (Windows: Win32 / Android: NativeActivity)。
// マウスの座標は論理解像度 (スキンの解像度) の座標で返す。
#include "Text.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sys {
    // イベントを処理する。終了の要求があれば false (DxLib の ProcessMessage が -1 を返す時に当たる)
    // order: 押した・離したを 1 回の処理に何個まで見せるか。「今押しているか」だけを見る処理は、
    // 1 回の間に押して離されると気づけないので、残りは次の InputTaken の後まで取っておく (Windows のみ)
    enum class InputOrder {
        All,            // 溜まっている分を全部処理する (InputTaken を呼ばないループ)
        EachKey,        // 同じキー・ボタンの変化は 1 回に 1 つまで (演奏: 違うキーの同時押しはそのまま届く)
        EachPress       // 何かを押したら、その後の変化は次の回に回す (メニュー・譜面制作: 押した順に、修飾キーも押した時のまま届く)
    };
    bool PumpEvents(InputOrder order = InputOrder::All);
    void InputTaken();          // 今の入力の状態を使い終わった (PumpEvents(EachKey / EachPress) が次の変化へ進める)
    bool QuitRequested();
    void RequestQuit();

    uint64_t Ticks();           // ミリ秒 (起動から)
    int64_t TicksUs();          // マイクロ秒 (起動から)
    int Rand(int max);          // 0～max (max を含む)
    void Delay(int ms);

    // ---- マウス (ボタンは 1: 左, 2: 右, 4: 中) ----
    enum MouseButton : int { MouseLeft = 1, MouseRight = 2, MouseMiddle = 4 };
    void MousePos(int& x, int& y);
    int MouseButtons();
    // マウスのボタンをウィンドウの通知だけで決める (実際のボタンの状態で戻さない)。台本どおりに動かす時に、送った通知でクリックするため (Windows のみ)
    void SetMouseFromMessagesOnly(bool on);
    int TakeWheel();            // 前に呼んでから回した量 (奥が正)
    void ShowCursor(bool show);

    // ---- タッチ (論理座標) ----
    struct Touch { int X = 0, Y = 0; int64_t Id = 0; };
    int TouchCount();
    bool GetTouch(int index, Touch& out);

    // ---- 文字入力 (IME を含む)。一度に 1 つだけ ----
    // 番号を返す (-1 は失敗)。maxBytes: UTF-8 の最大バイト数
    int BeginTextInput(const std::string& initial, size_t maxBytes, bool numberOnly = false);
    void EndTextInput(int handle);
    // 複数の入力欄がある時に、キーと IME を受け取る欄を選ぶ (BeginTextInput で作った欄は作った時に選ばれる)
    void SetActiveTextInput(int handle);
    // 0: 入力中, 1: 決定 (Enter), 2: キャンセル (Esc)
    int TextInputState(int handle);
    std::string TextInputString(int handle);
    void SetTextInputString(int handle, const std::string& text);
    void SetTextInputFont(int font);
    // 入力欄の文字・カーソル・変換中の文字を (x, y) から描く
    void DrawTextInput(int handle, float x, float y, gfx::Color color = 0xFFFFFF, gfx::Color cursor = 0xFFFFFF);

    // ---- キー (ゲームのキー設定は Windows の仮想キーコードで、Library/Input.hpp が扱う。ここは画面の操作用) ----
    enum class Key { Return, Escape };
    bool KeyDown(Key key);

    // ---- ファイルのドロップ ----
    void SetDropEnabled(bool enabled);
    std::vector<std::string> TakeDroppedFiles();
    size_t DroppedFileCount();

    void SetClipboard(const std::string& text);

    // ネイティブのウィンドウ (Windows は HWND。Android は nullptr)
    void* NativeWindow();
    // Windows のウィンドウのメッセージを先に受け取る (handled を true にすると既定の処理をしない)
    using MessageHandler = std::function<intptr_t(void* hwnd, unsigned msg, uintptr_t wparam, intptr_t lparam, bool& handled)>;
    void SetMessageHandler(MessageHandler handler);
}

#ifdef __ANDROID__
struct ANativeActivity;
namespace sys {
    // NativeActivity (Java の MainActivity を呼ぶ時に使う)
    ANativeActivity* NativeActivity();
    // 入力の時刻の基準 (ナノ秒、CLOCK_MONOTONIC。タッチ・キーのイベントの時刻と同じ時計)
    int64_t MonotonicNs();
    // 前に呼んでから新しく触れた指 (論理座標)。TimeNs は触れた時刻 (MonotonicNs と同じ時計)
    struct TouchDown { int X = 0, Y = 0; int64_t Id = 0; int64_t TimeNs = 0; };
    int TakeTouchDowns(TouchDown* out, int max);
}
#endif
