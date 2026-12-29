// 演奏: 譜面分岐 (分岐先の決定・切り替え・次郎形式の分岐)
#include "../Game.hpp"

auto Game::BranchDecide(const BranchData& branchdata) const -> BranchType {
    const JudgeData& judge = Chart.Judge[0];
    double value = 0;
    switch (branchdata.Type) {
    case IfBranchType::Perfect: value = judge.Branch.Accuracy; break;
    case IfBranchType::Roll: value = (double)judge.Branch.Roll; break;
    case IfBranchType::Score: value = (double)judge.Score; break;
    default: return Chart.NowBranchFlag;
    }
    return value < branchdata.MasterBranch ? (value < branchdata.ExpertBranch ? BranchType::Normal : BranchType::Expert) : BranchType::Master;
}

auto Game::BranchAnimationOf(BranchType from, BranchType to) -> ABranchType {
    if (from == to) { return ABranchType::Null; }
    if (from == BranchType::Normal) { return to == BranchType::Expert ? ABranchType::Normal_Expert : ABranchType::Normal_Master; }
    if (from == BranchType::Expert) { return to == BranchType::Normal ? ABranchType::Expert_Normal : ABranchType::Expert_Master; }
    if (from == BranchType::Master) { return to == BranchType::Normal ? ABranchType::Master_Normal : ABranchType::Master_Expert; }
    return ABranchType::Null;
}

void Game::BranchCleanup(double startms) {
    for (auto& note : Chart.RawNoteDatas) {
        if (note.AbsTime >= startms) { continue; }
        if (note.IsBranch != Chart.NowBranchFlag && note.IsBranch != BranchType::Null) {
            note.HitFlag = true;
            note.IsBranch = BranchType::NotDisplay;
        }
        else if (note.IsBranch == Chart.NowBranchFlag) {
            note.IsBranch = BranchType::Null;
        }
    }
}

void Game::JiroBranchUpdate(double now) {
    auto& branches = Chart.BranchDatas;
    if (Chart.NowBranchFlag == BranchType::Null || branches.empty()) { return; }
    size_t index = 0;
    for (size_t k = 1; k < branches.size(); ++k) {
        if (branches[k - 1].StartMs <= now) { index = k; }
    }
    auto& br = branches[index];
    Chart.JiroUpcomingStart = br.Start ? br.StartMs : std::numeric_limits<double>::infinity();
    if (!Chart.LevelHold && !br.Evaluated && br.AbsTime - 200.0 <= now) {
        if (br.AbsTime < now) { br.Evaluated = true; }
        Chart.JiroNext = BranchDecide(br);
        // 分岐が決まって分岐のアニメーションが始まった時から、決まった分岐の音符を判定する
        // (分岐の始まりの直前に早めに叩いても、新しい分岐の最初の音符を判定できるように)
        // 前の区間も分岐していて、今の分岐の音符が分岐の始まりまでに残っている時は、それを判定し終えるまで切り替えない
        if (br.Start && Chart.NowBranchFlag != Chart.JiroNext) {
            const int lane = Chart.JiroLaneOf(Chart.NowBranchFlag);
            bool pending = false;
            for (size_t k = Chart.JiroCursor[lane]; k < Chart.JiroLanes[lane].size(); ++k) {
                const auto& n = Chart.RawNoteDatas[Chart.JiroLanes[lane][k]];
                if (n.AbsTime >= br.StartMs) { break; }
                if (n.IsBranch != BranchType::Null && !n.HitFlag) { pending = true; break; }
            }
            if (!pending) { Chart.NowBranchFlag = Chart.JiroNext; }
        }
    }
    if (br.Start && br.StartMs - 50.0 < now) {
        BranchCleanup(br.StartMs);
        Chart.NowBranchFlag = Chart.JiroNext;
        br.Start = false;
        br.BranchFlag = false;
    }
    const int target = Chart.JiroLaneOf(Chart.JiroNext) + 1;
    if (Chart.JiroShown != target) {
        const auto wall = gameclock::Now();
        const int dir = target > Chart.JiroShown ? 1 : -1;
        if (!Chart.JiroAnimating) {
            Chart.JiroAnimating = true;
            Chart.JiroAnimTick = wall;
            Chart.NowBranchAnimation = BranchAnimationOf(Chart.JiroBranchOf(Chart.JiroShown - 1), Chart.JiroBranchOf(Chart.JiroShown - 1 + dir));
            Chart.BranchAnimationTime = 0.1;
            Chart.BranchAnimationTimer.Start();
        }
        else if (wall - Chart.JiroAnimTick > std::chrono::milliseconds(99)) {
            Chart.JiroAnimating = false;
            Chart.JiroShown += dir;
        }
    }
}

void Game::JiroPassNotes(double now) {
    const double judgenow = now - Config.JudgeOffset;
    const int lane = Chart.JiroLaneOf(Chart.NowBranchFlag);
    for (int other = 0; other < 3; ++other) {
        if (other == lane) { continue; }
        auto& list = Chart.JiroLanes[other];
        size_t& cur = Chart.JiroCursor[other];
        while (cur < list.size() && Chart.RawNoteDatas[list[cur]].AbsTime <= now) {
            auto& n = Chart.RawNoteDatas[list[cur]];
            if (n.IsBranch != BranchType::Null && n.NoteType >= '1' && n.NoteType <= '4') { n.HitFlag = true; }
            ++cur;
        }
    }
    auto& list = Chart.JiroLanes[lane];
    size_t& cur = Chart.JiroCursor[lane];
    if (cur >= list.size()) { return; }
    auto& n = Chart.RawNoteDatas[list[cur]];
    if (n.NoteType >= '5' && n.NoteType <= '9') {
        if (n.HitFlag || (n.RollEndTime != 0 && n.RollEndTime < now)) { ++cur; }     // 連打・風船は終わったら次へ
        return;
    }
    const bool last = cur + 1 >= list.size();
    const double next = last ? 0.0 : Chart.RawNoteDatas[list[cur + 1]].AbsTime;
    const bool passed = n.HitFlag || n.NoteType < '1' || n.NoteType > '4'
        || n.AbsTime + Config.JudgeBad < judgenow
        || (!last && n.AbsTime + Config.JudgeOk <= judgenow && next - Config.JudgeOk < judgenow);
    if (!passed || n.BigNoteTime != 0) { return; }
    if (!n.HitFlag && n.NoteType >= '1' && n.NoteType <= '4') {
        if (!Config.AutoPlay) {
            Chart.Judge[0].Hit(JudgeType::Bad, 0, '\0');
            HitAction(HitType::Empty);
            n.HitFlag = true;       // 種類は残すので、見逃した音符はそのまま流れていく
        }
        // オートは、画面が止まって過ぎた音符もこの後で叩くので、見逃しの印を付けない
    }
    ++cur;
}

auto Game::JiroCursorNote() -> NoteData* {
    const int lane = Chart.JiroLaneOf(Chart.NowBranchFlag);
    auto& list = Chart.JiroLanes[lane];
    size_t& cur = Chart.JiroCursor[lane];
    while (cur < list.size() && Chart.RawNoteDatas[list[cur]].HitFlag && Chart.RawNoteDatas[list[cur]].NoteType == '\0') { ++cur; }
    return cur < list.size() ? &Chart.RawNoteDatas[list[cur]] : nullptr;
}

void Game::BranchChange(const BranchData& branchdata) {
    const JudgeData& judge = Chart.Judge[0];
    double value = 0;
    switch (branchdata.Type) {
    case IfBranchType::Perfect: value = judge.Branch.Accuracy; break;
    case IfBranchType::Roll: value = (double)judge.Branch.Roll; break;
    case IfBranchType::Score: value = (double)judge.Score; break;
    default: return;
    }
    const BranchType next = value < branchdata.MasterBranch
        ? (value < branchdata.ExpertBranch ? BranchType::Normal : BranchType::Expert)
        : BranchType::Master;

    Chart.NowBranchAnimation = BranchAnimationOf(Chart.NowBranchFlag, next);
    Chart.NowBranchFlag = next;
}
