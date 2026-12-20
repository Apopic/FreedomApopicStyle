#include "../Game.hpp"

// 2 つの記録を合わせる。コースごとにスコアの高い方を採り、王冠は良い方を残す
static void MergeScoreRecord(json& into, const json& from) {
    if (!from.is_object()) { return; }
    if (!into.is_object()) { into = from; return; }
    auto number = [](const json& record, const char* name) { const auto it = record.find(name); return it != record.end() && it->is_number() ? it->get<double>() : 0.0; };
    for (const auto& [name, record] : from.items()) {
        if (!record.is_object()) { if (!into.contains(name)) { into[name] = record; } continue; }
        if (!into.contains(name) || !into[name].is_object()) { into[name] = record; continue; }
        const int crown = (int)std::max(number(into[name], "Crown"), number(record, "Crown"));
        if (number(record, "Score") > number(into[name], "Score")) { into[name] = record; }
        into[name]["Crown"] = crown;
    }
}

// scoredata.json: 譜面 (FavoriteKey) → { コース名: 記録, "Hash": 譜面の中身 }
json& Game::GetScoreCache() {
    if (!IsScoreCacheLoaded) {
        IsScoreCacheLoaded = true;
        ScoreCache = json::object();
        const json data = safefile::Read(GetExecutablePath() / "scoredata.json", [](const std::string& bytes) -> std::optional<json> {
            json value = json::from_bson(bytes, true, false);
            return value.is_object() ? std::optional<json>(std::move(value)) : std::nullopt;
        }).value_or(json::object());
        // 以前の版はゲームのフォルダを含む絶対パスで記録していた。ゲームごと移しても使えるよう、相対パスに直す
        for (const auto& [key, record] : data.items()) { MergeScoreRecord(ScoreCache[FavoriteKey(U8ToPath(key))], record); }
    }
    return ScoreCache;
}

bool Game::WriteScoreCache() {
    const std::vector<uint8_t> bson = json::to_bson(ScoreCache);
    return safefile::Write(GetExecutablePath() / "scoredata.json", std::string_view(reinterpret_cast<const char*>(bson.data()), bson.size()));
}

// 無くなった譜面 (前回の一覧・記録にあるもの) と同じ中身の譜面が別の場所にあれば、移したものとみなして付け替える
void Game::RelinkMovedCharts(const std::vector<std::pair<std::string, uint64_t>>& charts, const std::vector<std::pair<std::string, uint64_t>>& vanished) {
    std::unordered_set<std::string> present;
    std::unordered_map<uint64_t, std::vector<const std::string*>> byhash;
    ChartKeyByHash.clear();
    for (const auto& [key, hash] : charts) {
        present.insert(key);
        if (hash != 0) { byhash[hash].push_back(&key); ChartKeyByHash.try_emplace(hash, key); }
    }
    GetScoreCache();
    std::map<std::string, uint64_t> gone;
    for (const auto& [key, hash] : vanished) { if (!present.contains(key)) { gone[key] = hash; } }
    for (const auto& [key, record] : ScoreCache.items()) {
        if (present.contains(key) || !record.is_object()) { continue; }
        uint64_t hash = 0;
        if (const auto it = record.find("Hash"); it != record.end() && it->is_string()) { hash = std::strtoull(it->get<std::string>().c_str(), nullptr, 16); }
        gone.try_emplace(key, hash);
    }

    auto name = [](const std::string& key) { return key.substr(key.find_last_of('/') + 1); };
    auto find = [&](const std::string& key, uint64_t hash) -> std::string {
        if (const auto it = byhash.find(hash); hash != 0 && it != byhash.end()) {
            for (const auto* to : it->second) { if (name(*to) == name(key)) { return *to; } }
            return *it->second.front();
        }
        // 中身の分からない古い記録: 別の場所にあったゲームのフォルダの続きと同じなら、ゲームごと移したとみなす
        if (hash == 0 && U8ToPath(key).is_absolute()) {
            for (size_t at = key.find('/'); at != std::string::npos; at = key.find('/', at + 1)) {
                const std::string rest = key.substr(at + 1);
                if (rest.find('/') != std::string::npos && present.contains(rest)) { return rest; }
            }
        }
        return {};
    };
    bool scores = false, favorites = false, recent = false;
    if (!FavoritesLoaded) { LoadFavorites(); }
    if (!LastPlayedLoaded) { LoadLastPlayed(); }
    for (const auto& [key, hash] : gone) {
        const std::string to = find(key, hash);
        if (to.empty()) { continue; }
        // 元のファイルが残っている時 (コピーしただけ) と、外したドライブにある時は付け替えない
        const fs::path path = GetExecutablePath() / U8ToPath(key);
        std::error_code ec;
        if (fs::exists(path, ec) || ec || (hash != 0 && !fs::exists(path.root_path(), ec))) { continue; }
        if (ScoreCache.contains(key)) {
            const json record = ScoreCache[key];
            MergeScoreRecord(ScoreCache[to], record);
            ScoreCache.erase(key);
            scores = true;
        }
        if (Favorites.erase(key) > 0) { Favorites.insert(to); favorites = true; }
        if (const auto it = LastPlayed.find(key); it != LastPlayed.end()) {
            const int64_t time = it->second;
            LastPlayed.erase(it);
            auto& now = LastPlayed[to];
            now = std::max(now, time);
            recent = true;
        }
    }
    // 次に移された時に見分けられるよう、今の中身を記録に残す
    for (const auto& [key, hash] : charts) {
        if (hash == 0 || !ScoreCache.contains(key) || !ScoreCache[key].is_object()) { continue; }
        const std::string text = std::format("{:016x}", hash);
        auto& saved = ScoreCache[key]["Hash"];
        if (!saved.is_string() || saved.get<std::string>() != text) { saved = text; scores = true; }
    }
    if (scores) { WriteScoreCache(); }
    if (favorites) { SaveFavorites(); }
    if (recent) { SaveLastPlayed(); }
}

void Game::ScoreDataSave(uint64_t score, int crown, const JudgeData* result) {
    if (Editor.Testing) { return; }     // 譜面制作のテストプレイは記録しない

    const std::string ChartPath = FavoriteKey(Chart.OriginalData.ChartPath);
    std::string CourseName = magic_enum::enum_name((CourseType)CourseIndex).data();
    const ScoreData previous = ScoreDataLoad(Chart.OriginalData.ChartPath, numeric::Cast<int>(CourseIndex));

    GetScoreCache();
    // 壊れた記録 (オブジェクトでない値) があっても例外にしないよう、作り直してから書く
    if (!ScoreCache[ChartPath].is_object()) { ScoreCache[ChartPath] = json::object(); }
    if (!ScoreCache[ChartPath][CourseName].is_object()) { ScoreCache[ChartPath][CourseName] = json::object(); }
    if (Replay.ChartHash != 0) { ScoreCache[ChartPath]["Hash"] = std::format("{:016x}", Replay.ChartHash); }
    ScoreCache[ChartPath][CourseName]["Score"] = score;
    ScoreCache[ChartPath][CourseName]["Crown"] = crown;
    auto& record = ScoreCache[ChartPath][CourseName];
    // 判定数はベストスコアを出した演奏と組にする。王冠だけの更新では置き換えない。
    if (result && result->Score == score && (score > previous.Score || !previous.HasResult)) {
        record["Good"] = result->Good;
        record["Ok"] = result->Ok;
        record["Bad"] = result->Bad;
        record["Roll"] = result->Roll;
        record["MaxCombo"] = result->MaxCombo;
        record["Accuracy"] = result->Accuracy;
        record["HasResult"] = true;
    }
    else if (score != previous.Score) { record["HasResult"] = false; }

    if (!WriteScoreCache()) { ShowSelectMessage("記録を保存できませんでした (scoredata.json に書き込めません)"); }
}

auto Game::ScoreDataLoad(const fs::path& chartpath, int courseindex) -> ScoreData {

    ScoreData Score;
    std::string CourseName = magic_enum::enum_name((CourseType)courseindex).data();
    const json& data = GetScoreCache();

    auto chart = data.find(FavoriteKey(chartpath));
    if (chart == data.end() || !chart->is_object()) {
        return Score;
    }
    auto course = chart->find(CourseName);
    if (course == chart->end() || !course->is_object()) {
        return Score;
    }
    // 値の型が違う (壊れた記録) 時は読まない
    if (auto it = course->find("Score"); it != course->end() && it->is_number()) { Score.Score = it->get<decltype(Score.Score)>(); }
    if (auto it = course->find("Crown"); it != course->end() && it->is_number()) { Score.Crown = it->get<decltype(Score.Crown)>(); }
    auto count = [&](const char* name, uint64_t& value) {
        const auto it = course->find(name);
        if (it == course->end() || !it->is_number_integer() || (!it->is_number_unsigned() && it->get<int64_t>() < 0)) { return false; }
        value = it->get<uint64_t>();
        return true;
    };
    const auto has = course->find("HasResult"), accuracy = course->find("Accuracy");
    Score.HasResult = has != course->end() && has->is_boolean() && has->get<bool>()
        && count("Good", Score.Good) && count("Ok", Score.Ok) && count("Bad", Score.Bad)
        && count("Roll", Score.Roll) && count("MaxCombo", Score.MaxCombo)
        && accuracy != course->end() && accuracy->is_number();
    if (Score.HasResult) {
        Score.Accuracy = accuracy->get<double>();
        Score.HasResult = std::isfinite(Score.Accuracy) && Score.Accuracy >= 0 && Score.Accuracy <= 100;
    }
    return Score;
}

void Game::ResultEnd() {
    if (IsMulti) {
        ResultIndex = 0;
        Online.FinishSent = false;
        Online.LaneIds.clear();
        Chart.Init(true);
        return;
    }
    // オートプレイ (途中で切り替えた場合も) とリプレイの結果は記録に残さない
    else if (Chart.AutoUsed || Config.AutoPlay || Replay.Playing) {}
    else if (const ScoreData saved = ScoreDataLoad(Chart.OriginalData.ChartPath, numeric::Cast<int>(CourseIndex));
        Chart.Judge[0].Score > saved.Score || CrownIndex > saved.Crown || (!saved.HasResult && Chart.Judge[0].Score == saved.Score)) {
        // スコアと王冠はそれぞれ最高記録を残す (王冠だけ更新した場合も保存する)
        ScoreDataSave(std::max(Chart.Judge[0].Score, saved.Score), std::max(CrownIndex, saved.Crown), &Chart.Judge[0]);
    }

    CrownIndex = 0;
    Dan.Reset();
    Chart.Init(true);
    ReplayEnd();
}

int Game::ResultCrown(const JudgeData& judge) {
    if (judge.Accuracy < 75) { return 0; }
    if (judge.Accuracy < 90) { return 1; }
    return judge.Bad != 0 ? 2 : judge.Ok != 0 ? 3 : 4;
}

void Game::ResultDraw() {

    gfx::SetBlend(gfx::Blend::None);
    Skin.Base->Result.Image.BackGround.Draw({});
    Skin.Base->Result.Image.JudgeScore.Draw({});
    Skin.Base->Result.Image.Accuracy.Draw({});
    Skin.Base->Result.Image.Score.Draw({});

    auto ScoreDraw = [&](uint64_t num) {
        int digit = exmath::digit(num);
        float offset = 0;
        int i = 0;
        do {
            Skin.Base->Result.Image.Number.Draw({ offset + Skin.Base->Result.Config.ScorePos.X, Skin.Base->Result.Config.ScorePos.Y }, num % 10);
            num /= 10;
            ++i;
            offset -= Skin.Base->Result.Image.Number.Size.Width;
        } while (i < digit);
        };
    auto AccuracyDraw = [&](double Rate) {

        int iRate = numeric::Cast<int>(Rate * 100);
        int digit = exmath::digit(iRate) + 2;
        if (iRate == 0) {
            digit = 5;
        }

        float offset = 0;
        Skin.Base->Result.Image.Number.Draw({ offset + Skin.Base->Result.Config.AccracyPos.X, Skin.Base->Result.Config.AccracyPos.Y }, 11);
        offset -= Skin.Base->Result.Image.Number.Size.Width;
        --digit;

        int i = 0;
        do {
            if (i == 2) {
                Skin.Base->Result.Image.Number.Draw({ offset + Skin.Base->Result.Config.AccracyPos.X, Skin.Base->Result.Config.AccracyPos.Y }, 12);
            }
            else {
                Skin.Base->Result.Image.Number.Draw({ offset + Skin.Base->Result.Config.AccracyPos.X, Skin.Base->Result.Config.AccracyPos.Y }, iRate % 10);
                iRate /= 10;
            }
            ++i;
            offset -= Skin.Base->Result.Image.Number.Size.Width;
        } while (i < digit);
        };
    auto JudgeDraw = [&](const Pos2D<float>& Pos, uint64_t num) {
        int digit = exmath::digit(num) + 1;
        float offset = Skin.Base->Result.Image.Number.Size.Width * digit;
        Skin.Base->Result.Image.Number.Draw({ offset + Pos.X, Pos.Y }, 10);
        offset -= Skin.Base->Result.Image.Number.Size.Width;
        --digit;
        size_t i = 0;
        do {
            Skin.Base->Result.Image.Number.Draw({ offset + Pos.X, Pos.Y }, num % 10);
            num /= 10;
            ++i;
            offset -= Skin.Base->Result.Image.Number.Size.Width;
        } while (i < digit);
        };

    JudgeData Judge = Chart.Judge[ResultIndex];

    ScoreDraw(Judge.Score);
    AccuracyDraw(Judge.Accuracy);
    JudgeDraw(Skin.Base->Result.Config.GoodPos, Judge.Good);
    JudgeDraw(Skin.Base->Result.Config.OkPos, Judge.Ok);
    JudgeDraw(Skin.Base->Result.Config.BadPos, Judge.Bad);
    JudgeDraw(Skin.Base->Result.Config.RollPos, Judge.Roll);
    JudgeDraw(Skin.Base->Result.Config.MaxComboPos, Judge.MaxCombo);

    if (!Chart.IsDanMode()) { CrownIndex = ResultCrown(Judge); }
    else {
        CrownIndex = DanCrown();

        // 各条件の結果を一覧表示する
        const int lineheight = 16 + 6;
        const int y0 = Skin.Info.Resolution.Y - 24 - lineheight * (int)Dan.Exams.size();
        for (size_t i = 0; i < Dan.Exams.size(); ++i) {
            const auto& e = Dan.Exams[i];
            const char* status = "";
            unsigned int color = gfx::Rgb(255, 255, 255);
            switch (e.Status) {
            case ExamStatus::Gold: status = "金合格"; color = gfx::Rgb(255, 215, 0); break;
            case ExamStatus::Red: status = "合格"; color = gfx::Rgb(255, 110, 110); break;
            default: status = "不合格"; color = gfx::Rgb(160, 160, 160); break;
            }
            const std::string prefix = e.Song >= 0 ? std::to_string(e.Song + 1) + "曲目 " : "全体 ";
            const std::string line = prefix + ExamConditionText(e.Exam) + "  結果: " + ExamValueText(e.Exam.ExamType, e.Value) + "  " + status;
            txt::Draw(txt::DefaultFont(), (float)(24), (float)(y0 + lineheight * (int)i), line.c_str(), color);
        }
    }

    Skin.Base->Result.Image.Crown.Draw({}, CrownIndex);
    DrawFitScreen(Skin.Base->Result.Font.Title, Skin.Base->Result.Config.TitlePos, Chart.OriginalData.Title);
    DrawFitScreen(Skin.Base->Result.Font.SubTitle, Skin.Base->Result.Config.SubTitlePos, Chart.OriginalData.Subtitle);
    if (const std::string& title = LaneTitle(IsMulti ? (size_t)ResultIndex : 0); !title.empty()) {
        Skin.Base->Result.Font.TitleName.Draw(
            Skin.Base->Result.Config.TitleNamePos,
            gfx::Rgb(255, 255, 255),
            gfx::Rgb(0, 0, 0),
            GetStrlenCached(title, Skin.Base->Result.Font.TitleName.Handle),
            title
        );
    }
    if (!IsMulti) {
        Skin.Base->Result.Font.PlayerName.Draw(
            Skin.Base->Result.Config.PlayerNamePos,
            gfx::Rgb(255, 255, 255),
            gfx::Rgb(0, 0, 0),
            GetStrlenCached(Config.PlayerName, Skin.Base->Result.Font.PlayerName.Handle),
            Config.PlayerName
        );
    }
    else if (IsMulti) {
        Skin.Base->Result.Font.PlayerName.Draw(
            Skin.Base->Result.Config.PlayerNamePos,
            gfx::Rgb(255, 255, 255),
            gfx::Rgb(0, 0, 0),
            GetStrlenCached(Names[ResultIndex], Skin.Base->Result.Font.PlayerName.Handle),
            Names[ResultIndex]
        );
    }

    if (Config.ScoreMeter && !IsMulti && HitStats.LastPlay.Count > 0) {
        auto& font = ConfigSmallFont();
        const float resx = (float)Skin.Info.Resolution.X, resy = (float)Skin.Info.Resolution.Y;
        DrawHitErrorMeter(resx * 0.5f, resy - font.Size * 2.0f - 30.0f, 420.0f, &HitStats.LastPlay, false, &font);
    }

#ifdef __ANDROID__
    if (!IsMulti || IsHost()) {
        Skin.Base->Result.Image.Back.Draw({});
    }
#endif
}

void Game::ResultProc() {
    UpdateFullComboVoice(gameclock::Now());
    if (Exporting()) { return; }
    if (Replay.Open) { ReplayPanelProc(); return; }

    if (ReplayOpenButtonShown()) {
        const PointerState pointer = ReadPointer();
        if (pointer.LeftPressed && ReplayOpenButton().Contains(pointer.X, pointer.Y)) { ReplayPanelOpen(FavoriteKey(Chart.OriginalData.ChartPath)); return; }
    }

    auto BackInputProc = [&] {
        if (!IsMulti) {
            Skin.Base->SongSelect.SE.Don.Play();
            NowScene = PrevScene;
        }
        else if (IsHost()) {
            Skin.Base->SongSelect.SE.Don.Play();
            // 全員を待機室へ戻す (RoomState を受け取ると各自が待機室へ移動する)
            Online.Net.Send(fasnet::Msg::ReturnLobby);
        }
        };

#ifndef __ANDROID__
    if (!IsMulti) { Input::GetInstance().HitKeyProcess(VK_F9, KeyState::Down, [&] { ReplayPanelOpen(FavoriteKey(Chart.OriginalData.ChartPath)); }); }
    // Enter・Esc で戻る (戻る時はドンを鳴らす)
    Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, BackInputProc);
    {
        // ゲームパッドはドンのボタンでも戻る。演奏の終わりの連打で飛ばさないよう、結果が出てから少しの間は受け付けない
        static int64_t last = 0, shown = 0;
        const int64_t now = RawKeyboard::Now();
        if (now - last > RawKeyboard::MsToTicks(500)) { shown = now; }
        last = now;
        const bool open = now - shown > RawKeyboard::MsToTicks(1000);
        for (const auto* keys : { &Config.DonInputLeft, &Config.DonInputRight }) {
            for (int key : *keys) {
                if (gamepad::IsCode(key)) { Input::GetInstance().HitKeyProcess(key, KeyState::Down, [&] { if (open) { BackInputProc(); } }); }
            }
        }
    }
    if (NowScene == Scene::Result) { Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, BackInputProc); }
#else
    Touch.Process(TouchType::Other, BackInputProc, Skin.Base->Result.Image.Back);
#endif

    if (IsMulti && LaneCount() >= 2) {

#ifndef __ANDROID__
        Input::GetInstance().HitKeyProcess(VK_LEFT, KeyState::Down, [&] {
            Skin.Base->SongSelect.SE.Ka.Play();
            ResultIndex = std::max(ResultIndex - 1, 0);
            }, Config.KeyHoldProcInterval);
        Input::GetInstance().HitKeyProcess(VK_RIGHT, KeyState::Down, [&] {
            Skin.Base->SongSelect.SE.Ka.Play();
            ResultIndex = std::clamp(ResultIndex + 1, 0, std::max((int)LaneCount() - 1, 0));
            }, Config.KeyHoldProcInterval);
#else
        Touch.Process(TouchType::LeftKa, [&] {
            Skin.Base->SongSelect.SE.Ka.Play();
            ResultIndex = std::max(ResultIndex - 1, 0);
            });
        Touch.Process(TouchType::RightKa, [&] {
            Skin.Base->SongSelect.SE.Ka.Play();
            ResultIndex = std::clamp(ResultIndex + 1, 0, std::max((int)LaneCount() - 1, 0));
            });
#endif
    }
}
