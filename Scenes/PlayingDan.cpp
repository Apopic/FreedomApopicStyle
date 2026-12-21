// 演奏: 段位道場の条件 (表示の文・数え方・合否)
#include "../Game.hpp"

const char* Game::ExamLabel(ExamTypes type) {
    switch (type) {
    case ExamTypes::Accuracy: return "精度";
    case ExamTypes::Good: return "良";
    case ExamTypes::Ok: return "可";
    case ExamTypes::Bad: return "不可";
    case ExamTypes::Score: return "スコア";
    case ExamTypes::Roll: return "連打";
    case ExamTypes::HitNote: return "叩けた数";
    case ExamTypes::MaxCombo: return "最大コンボ";
    default: return "?";
    }
}

std::string Game::ExamValueText(ExamTypes type, double value) {
    if (type == ExamTypes::Accuracy) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f%%", value);
        return buf;
    }
    return std::to_string((int64_t)value);
}

std::string Game::ExamConditionText(const ExamData& exam) {
    return std::string(ExamLabel(exam.ExamType)) + " " + ExamValueText(exam.ExamType, exam.PassVal[0])
        + (exam.Range == ExamRange::Less ? " 未満" : " 以上")
        + " (金 " + ExamValueText(exam.ExamType, exam.PassVal[1]) + ")";
}

auto Game::DanTotalCounters() const -> DanCounters {
    const JudgeData& j = Chart.Judge[0];
    return { j.Accuracy, j.Good, j.Ok, j.Bad, j.Score, j.Roll, j.HitNote, j.MaxCombo };
}

auto Game::DanSongCounters() const -> DanCounters {
    const JudgeData& j = Chart.Judge[0];
    const JudgeData& b = Dan.SongStart;
    DanCounters c;
    c.Good = j.Good - b.Good;
    c.Ok = j.Ok - b.Ok;
    c.Bad = j.Bad - b.Bad;
    c.Score = j.Score - b.Score;
    c.Roll = j.Roll - b.Roll;
    c.HitNote = j.HitNote - b.HitNote;
    c.MaxCombo = Dan.SongMaxCombo;
    c.Accuracy = c.HitNote != 0 ? (c.Good + c.Ok * 0.5) / (double)c.HitNote * 100.0 : 0.0;
    return c;
}

double Game::ExamCounterValue(ExamTypes type, const DanCounters& c) {
    switch (type) {
    case ExamTypes::Accuracy: return c.Accuracy;
    case ExamTypes::Good: return (double)c.Good;
    case ExamTypes::Ok: return (double)c.Ok;
    case ExamTypes::Bad: return (double)c.Bad;
    case ExamTypes::Score: return (double)c.Score;
    case ExamTypes::Roll: return (double)c.Roll;
    case ExamTypes::HitNote: return (double)c.HitNote;
    case ExamTypes::MaxCombo: return (double)c.MaxCombo;
    default: return 0.0;
    }
}

auto Game::EvaluateExam(const ExamData& exam, double value, bool finished) -> ExamStatus {
    if (exam.Range == ExamRange::Less) {
        if (value >= exam.PassVal[0]) { return ExamStatus::Fail; }
        return value < exam.PassVal[1] ? ExamStatus::Gold : ExamStatus::Red;
    }
    if (value >= exam.PassVal[1]) { return ExamStatus::Gold; }
    if (value >= exam.PassVal[0]) { return ExamStatus::Red; }
    return finished ? ExamStatus::Fail : ExamStatus::NotYet;
}

void Game::UpdateDanExams(bool songfinished) {
    if (!Dan.Active || Chart.Judge.empty()) {
        return;
    }
    // 曲内のコンボ (前の曲から続くコンボは数えない)
    const uint64_t combo = Chart.Judge[0].Combo;
    Dan.SongCombo = combo < Dan.LastCombo ? combo : Dan.SongCombo + (combo - Dan.LastCombo);
    Dan.LastCombo = combo;
    Dan.SongMaxCombo = std::max(Dan.SongMaxCombo, Dan.SongCombo);

    const bool lastsong = Dan.SongIndex + 1 >= Dan.Course.DanSongs.size();
    const DanCounters total = DanTotalCounters();
    const DanCounters song = DanSongCounters();

    for (auto& e : Dan.Exams) {
        if (e.Final || (e.Song >= 0 && (size_t)e.Song != Dan.SongIndex)) {
            continue;
        }
        const bool global = e.Song < 0;
        const bool finished = songfinished && (!global || lastsong);
        e.Value = ExamCounterValue(e.Exam.ExamType, global ? total : song);
        e.Status = EvaluateExam(e.Exam, e.Value, finished);
        if (e.Status == ExamStatus::Fail) {
            e.Final = true;
            if (!Dan.Failed) {
                Dan.Failed = true;
                if (!Replay.Seeking) { Skin.Base->Playing.SE.DanFall.Play(); }
            }
        }
        if (finished) {
            e.Final = true;
        }
    }
}

int Game::DanCrown() const {
    if (Dan.Failed) { return 0; }
    bool gold = true;
    for (const auto& e : Dan.Exams) {
        if (e.Status == ExamStatus::Fail || e.Status == ExamStatus::NotYet) { return 0; }
        gold = gold && e.Status == ExamStatus::Gold;
    }
    return gold ? 3 : 2;
}
