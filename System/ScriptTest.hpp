// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    // ===================================================================== 台本どおりに動かす (System/ScriptTest.cpp)
    // FreedomApopicStyle.exe --script <台本> [--report <結果を書くファイル>]
    // 選曲・演奏・記録・リプレイ・読み直しを、人の操作なしで確かめる。UnitTests/play.bat から使う
    struct ScriptState {
        bool Active = false, Done = false;
        fs::path File, Report;
        std::vector<std::string> Lines;
        size_t At = 0;
        std::chrono::steady_clock::time_point LineStarted{}, Hold{};
        bool Fresh = true;
        std::vector<std::string> Log;
        int Checks = 0, Failed = 0, ExitCode = 0;
        // 演奏の打鍵 (hit on): 譜面の音符から、人が叩いたような打鍵の予定を作る
        bool Hit = false;
        struct Plan { double At; int Key; };
        std::vector<Plan> Plans;
        size_t Next = 0, PlannedSong = SIZE_MAX;
        std::vector<int> Pressed;           // 1 回の Proc だけ押しておくキー
        std::vector<std::pair<std::chrono::steady_clock::time_point, int>> KeyUps;
        uint32_t Random = 1234;
        int ImportAnswer = 0;               // 取り込みで同じ名前があった時の答え (IDYES / IDNO / それ以外はキャンセル)
        // マウス (click): 押している間は ReadPointer がこの位置とボタンを返す
        bool Mouse = false;
        bool MouseMessages = false;         // mouse messages: クリックをウィンドウの通知として送る (本物のマウスと同じ道)
        int MouseX = 0, MouseY = 0, MouseButtons = 0, MouseFrames = 0;
        // フレームの速さ (fps): 前回の fps からのフレーム数と時間
        size_t Frames = 0;
        std::chrono::steady_clock::time_point FramesFrom{};
    } Script;
#ifndef __ANDROID__
    void ScriptBegin(const fs::path& file, const fs::path& report);
    void ScriptTick();
    void ScriptKeys();
    void ScriptFinish();
    bool ScriptLine(const std::string& line, double elapsed);
#endif
#endif // FAS_GAME_MEMBER_DECLARATIONS
