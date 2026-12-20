// 演奏: スキンの音声 (コンボ・フルコンボなど)
#include "../Game.hpp"

void Game::SkinVoiceReset() {
    SkinVoice = SkinVoiceState();
    PlayerCharAnim = {};
    RemotePlayerCharAnim = {};
    // Keep the judgement targets before hit processing clears NoteType. In Jiro
    // charts, notes written behind a later judgement time are visual dummies.
    double furthest[3] = {-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (auto& note : Chart.RawNoteDatas) {
        note.FullComboNormal = note.NoteType >= '1' && note.NoteType <= '4';
        const bool target = note.FullComboNormal || (note.NoteType >= '5' && note.NoteType <= '7') || note.NoteType == '9';
        note.FullComboTarget = false;
        note.FullComboHit = false;
        if (!target || note.IsBranch == BranchType::NotDisplay) { continue; }
        for (int lane = 0; lane < 3; ++lane) {
            if (note.IsBranch != BranchType::Null && Chart.JiroLaneOf(note.IsBranch) != lane) { continue; }
            if (!Config.JiroChartMode || note.AbsTime + Config.JudgeBad >= furthest[lane]) { note.FullComboTarget = true; }
            furthest[lane] = std::max(furthest[lane], note.AbsTime);
        }
    }
    if (Chart.BranchDatas.empty() && std::ranges::all_of(Chart.RawNoteDatas, [](const NoteData& n) { return n.IsBranch == BranchType::Null; })) {
        double end = -std::numeric_limits<double>::infinity();
        for (const auto& note : Chart.RawNoteDatas) {
            if (note.FullComboTarget) { end = std::max(end, std::max(note.AbsTime, note.RollEndTime)); }
        }
        SkinVoice.UnbranchedEnd = end;
    }
}

void Game::UpdateFullComboVoice(std::chrono::steady_clock::time_point now) {
    if(Chart.Judge.empty())return;
    auto& pl=Skin.Base->Playing;
    if (SkinVoice.FullComboPlayed) {
        if (!VoicePlaying(pl.SE.FullComboVoice) && !SkinVoice.FullComboEndedAt) { SkinVoice.FullComboEndedAt = now; }
        return;
    }
    if (!Chart.NowTime.IsRunning()) { return; }
    const double chartNow = ChartNowTime(1000) + Training.Offset;
    if (SkinVoice.UnbranchedEnd && chartNow < *SkinVoice.UnbranchedEnd) {
        SkinVoice.FullComboAt.reset();
        return;
    }
    bool complete = true, hasNormal = false;
    double end = -std::numeric_limits<double>::infinity();
    for (const auto& note : Chart.RawNoteDatas) {
        if (!note.FullComboTarget || note.IsBranch == BranchType::NotDisplay) { continue; }
        if (note.IsBranch != BranchType::Null && note.IsBranch != Chart.NowBranchFlag) { continue; }
        end = std::max(end, std::max(note.AbsTime, note.RollEndTime));
        if (note.FullComboNormal) { hasNormal = true; complete = complete && note.FullComboHit; }
    }
    complete = complete && hasNormal && chartNow >= end;
    if (!complete) { SkinVoice.FullComboAt.reset(); return; }
    if (!SkinVoice.FullComboAt) { SkinVoice.FullComboAt = now; }
    if(!SkinVoice.FullComboPlayed && SkinVoice.FullComboAt && std::chrono::duration<double,std::milli>(now-*SkinVoice.FullComboAt).count()>=pl.Config.FullComboVoiceDelay) {
        pl.SE.FullComboVoice.SetVolume(numeric::Cast<float>(Chart.OriginalData.SeVolume*(Config.SEVolume/100.0)));
        PlayPlayingSound(pl.SE.FullComboVoice);SkinVoice.FullComboPlayed=true;
    }
}

bool Game::WaitForFullComboVoice(std::chrono::steady_clock::time_point now) {
    if (IsMulti || !snd::IsValid(Skin.Base->Playing.SE.FullComboVoice.Handle)) { return false; }
    UpdateFullComboVoice(now);
    if (!SkinVoice.FullComboAt) { return false; }
    if (!SkinVoice.FullComboPlayed || !SkinVoice.FullComboEndedAt) { return true; }
    return std::chrono::duration<double, std::milli>(now - *SkinVoice.FullComboEndedAt).count()
        < std::max(0.0, Skin.Base->Playing.Config.FullComboResultDelay);
}

void Game::SkinVoiceUpdate() {
    if (Chart.Judge.empty()) return;
    const auto combo = Chart.Judge[0].Combo;
    for (const auto& [at,voice] : Skin.Base->Playing.SE.ComboVoice) {
        if (SkinVoice.LastCombo < at && at <= combo && voice) {
            voice->SetVolume(numeric::Cast<float>(Chart.OriginalData.SeVolume*(Config.SEVolume/100.0)));
            PlayPlayingSound(*voice);
        }
    }
    UpdateFullComboVoice(gameclock::Now());
    SkinVoice.LastCombo = combo;
}
