// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    double ScoreRateCalc(double judge, double basis);

    void SetSpeed();

	uint64_t AllNoteCounter(std::vector<std::string_view>& lines);

    void LoadingDraw();
    // 次郎のギミック譜面らしさを命令の値から判断する
    // 負の #BPMCHANGE・#MEASURE、極端な #SCROLL・#MEASURE、負の #DELAY は、次郎の計算 (切り捨て・32 bit のあふれ) に頼ったギミックでよく使われる
    static bool RequiresJiroTiming(const std::vector<std::string_view>& lines);
    bool AskTemporaryJiroMode();
    void LoadingProc();
#endif // FAS_GAME_MEMBER_DECLARATIONS
