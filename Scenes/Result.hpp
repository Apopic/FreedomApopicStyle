// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    int ResultIndex = 0;
    int CrownIndex = 0;
    static int ResultCrown(const JudgeData& judge);     // 0 なし 1 クリア 2 合格 3 フルコンボ 4 全良

    json ScoreCache;
    bool IsScoreCacheLoaded = false;

    json& GetScoreCache();
    bool WriteScoreCache();
    void ScoreDataSave(uint64_t score, int crown, const JudgeData* result = nullptr);
    ScoreData ScoreDataLoad(const fs::path& chartpath, int courseindex);
    void ResultEnd();
    void ResultDraw();
    void ResultProc();
#endif // FAS_GAME_MEMBER_DECLARATIONS
