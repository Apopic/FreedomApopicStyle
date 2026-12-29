// 演奏: 開始と終了・毎フレームの判定と入力・オンラインの打撃
#include "../Game.hpp"

double Game::ChartNowTime(uint64_t elapsed, bool FrameCounter, double fastdrawrate, double extendrate) const {
    double ret = 0;
    if (FrameCounter && !gameclock::IsManual()) {      // 動画に書き出す時は、フレームの時刻が正確に決まっている
        double hz = RefreshRate * extendrate;
        double frame = ((long long)((Chart.NowTime.GetElapsed().Second() * RefreshRate) * hz) + fastdrawrate) / hz;
        ret = (1000.0 * frame) / (double)RefreshRate;
    }
    else {
        ret = Chart.NowTime.GetElapsed().Second() * elapsed;
    }
    return ret * Chart.SongSpeed;
}

const std::string& Game::LaneTitle(size_t lane) const {
    static const std::string empty;
    if (!IsMulti) { return lane == 0 ? Config.TitleName : empty; }
    return lane < Titles.size() ? Titles[lane] : empty;
}

void Game::PlayingInit() {
    PlayingPause = {};
    PlayingPauseNextAllowed = {};
    PlayingBlackout = {};
    SkinVoiceReset();
    Chart.PrepareJudgementWindow();
    BeginPlayStats();
    ReplayRecordInit();
#ifndef __ANDROID__
    RecorderStart();
#endif
    if (IsMulti) {
        // 自分を 0 番レーンに、他のプレイヤーをルームの並び順で続ける
        Online.LaneIds.assign(1, Online.MyId);
        for (const auto& player : Online.Room.Players) {
            if (player.Id != Online.MyId && player.InPlay() && Online.LaneIds.size() < fasnet::MaxPlayers) {
                Online.LaneIds.push_back(player.Id);
            }
        }
        Names.clear();
        Titles.clear();
        for (uint32_t id : Online.LaneIds) {
            const auto* player = Online.Room.Find(id);
            Names.push_back(player != nullptr ? player->Name : Config.PlayerName);
            Titles.push_back(player != nullptr ? player->Title : Config.TitleName);
        }
        Chart.Judge.resize(std::max(Chart.Judge.size(), LaneCount()));
        HitNote.resize(std::max(HitNote.size(), LaneCount()));
        for (size_t lane = 1; lane < Chart.Judge.size(); ++lane) {
            Chart.Judge[lane] = JudgeData();
        }
    }
    for (auto&& taiko : MiniTaikoFlash) {
        taiko.Reset();
    }
    ReplaySeekInit();
}

void Game::PlayingEnd() {
#ifndef __ANDROID__
    if (Recorder.Active && Recorder.SongStarted) { Recorder.Songs.back().Until = RecorderSeconds(); }
#endif
    Chart.SongData.Delete();
    Chart.Movie.Delete();
    if (NowScene == Scene::Result) {
        FinishPlayStats();
        ReplayRecordSave();
    }
    else if (NowScene != Scene::Loading) { ReplayEnd(); }
    PlayingPause = {};
}

void Game::HitAction(HitType type) {
    if (!IsMulti || NowScene != Scene::Playing || Online.Room.Players.size() < 2) {
        return;
    }
    fasnet::HitEvent hit;
    hit.PlayerId = Online.MyId;
    hit.Lane = (int8_t)type;
    hit.Judge = (int8_t)Chart.Judge[0].HitJudge;
    hit.NoteType = Chart.Judge[0].NoteType;
    hit.RollCount = (uint32_t)std::min<uint64_t>(Chart.Judge[0].Rolls.NowCount, UINT32_MAX);
    hit.Score = ToScore(Chart.Judge[0]);
    Online.Net.Send(fasnet::Msg::Hit, hit);
}

void Game::ApplyRemoteHit(const fasnet::HitEvent& hit) {
    if (NowScene != Scene::Playing) {
        return;
    }
    auto it = std::ranges::find(Online.LaneIds, hit.PlayerId);
    if (it == Online.LaneIds.end() || it == Online.LaneIds.begin()) {
        return;
    }
    const size_t lane = (size_t)(it - Online.LaneIds.begin());
    if (lane >= Chart.Judge.size() || lane >= HitNote.size() || lane >= 4) {
        return;
    }
    const JudgeType judge = (JudgeType)hit.Judge;
    switch ((HitType)hit.Lane) {
    case HitType::DonLeft:
    case HitType::KaLeft:
    case HitType::DonRight:
    case HitType::KaRight:
        MiniTaikoFlash[hit.Lane + 4 * lane].Start();
        if (judge != JudgeType::None) {
            HitNote[lane].Add(HitNoteData(hit.NoteType, judge));
        }
        break;
    case HitType::DonBig:
    case HitType::KaBig:
        MiniTaikoFlash[(hit.Lane - 4) + 4 * lane].Start();
        MiniTaikoFlash[(hit.Lane - 2) + 4 * lane].Start();
        if (judge != JudgeType::None) {
            HitNote[lane].Add(HitNoteData(hit.Lane == (int)HitType::DonBig ? '3' : '4', judge));
        }
        break;
    default:
        break;
    }
    FromScore(Chart.Judge[lane], hit.Score);
    // 連打の打数・風船の残り打数 (少しの間叩かれなければ消す)
    Chart.Judge[lane].Rolls.NowCount = hit.RollCount;
    if (lane < std::size(RemoteRollAt)) { RemoteRollAt[lane] = std::chrono::steady_clock::now(); }
}

void Game::PlayingProc() {
    if (UpdatePlayingBlackout()) { return; }
    if (!Exporting() && PlayingPauseProc()) { return; }
    if (Config.AutoPlay) { Chart.AutoUsed = true; }

    // オンライン: サーバーが決めた時刻 (往復遅延を補正済み) になったら全員同時に開始する
    if (IsMulti && Online.StartPending && std::chrono::steady_clock::now() >= Online.StartAt) {
        Online.StartPending = false;
        Chart.NowTime.Start();
#ifndef __ANDROID__
        LastHitTick = RawKeyboard::Now();
#endif
    }

    // リプレイは、記録した時の判定と同じ時刻で判定する (曲の開始だけは今の時刻に合わせる)
    const double ClockTime = ChartNowTime(1000) + Training.Offset;
    const double NowTime = Replay.Step ? *Replay.Step : ClockTime;
    // オート: 画面がしばらく止まった時は、その間に過ぎた音符も今のフレームで叩く (見逃しにしない)。
    // 止まっている間 (小節の移動など) に過ぎた音符は叩かないように、フレームの初めに動いていたかで決める
    const bool AutoHits = Config.AutoPlay && Chart.NowTime.IsRunning();
    const double ScanWindow = Config.JudgeBad + (AutoHits && std::isfinite(Chart.ScanTime) ? std::max(0.0, NowTime - Chart.ScanTime) : 0.0);
    Chart.UpdateScanStart(NowTime, ScanWindow);
#ifndef __ANDROID__
    const int64_t NowTick = RawKeyboard::Now();
    bool SkipKeyEvents = false;
#endif

    if (Chart.NowTime.IsRunning()) {
        if (Chart.SongBlankTime < ClockTime && Chart.SongBlankTime + 128 > ClockTime && !SongPlaying()) {
            if (Training.BarlineIndex < Chart.AllBarlineCount) {
                // 開始タイミングを検出したフレームまでの遅れ (最大 1 フレーム程度) だけ先から再生し、譜面と音を揃える
                PlaySongFrom(ClockTime - Chart.SongBlankTime);
            }
        }
        else if (Chart.SongBlankTime + 5000 < NowTime && !SongPlaying()) {
            if (!Calib.Active && (!Config.TrainingMode || Dan.Active)
                && WaitForFullComboVoice(gameclock::Now())) { return; }
            if (Dan.Active) {
                // 曲の終わり: この曲の個別条件 (最終曲なら全体条件も) を確定し、次の曲かリザルトへ
                UpdateDanExams(true);
                if (!Dan.Failed && Dan.SongIndex + 1 < Dan.Course.DanSongs.size()) {
                    BeginPlayingBlackout(PlayingBlackoutKind::DanNext);
                }
                else {
                    NowScene = Scene::Result;
                }
                return;
            }
            if (!IsMulti && Config.TrainingMode) {
                NowScene = Scene::Loading;
                return;
            }
            if (Calib.Active) {
                // オフセット調整: ずれをまとめて設定画面へ戻る
                Calib.Finished = true;
                Calib.Result = SummarizeHitErrors(HitStats.Play, HitErrorLimit());
                NowScene = Scene::ConfigMenu;
                return;
            }
            if (!IsMulti) {
                NowScene = Scene::Result;
                return;
            }
            // オンライン: 自分の結果を送り、全員が終わるまで待つ (OnRoomChanged でリザルトへ)
            if (!Online.FinishSent) {
                Online.FinishSent = true;
                Online.Net.Send(fasnet::Msg::Finish, ToScore(Chart.Judge[0]));
            }
        }
    }

    if (Config.JiroChartMode) {
        JiroBranchUpdate(NowTime);
    }
    else if (Chart.NowBranchFlag != BranchType::Null && !Chart.LevelHold) {
        for (size_t i = 0, size = Chart.BranchDatas.size(); i < size; ++i) {
            if (Chart.BranchDatas[i].AbsTime < NowTime && Chart.BranchDatas[i].Start) {
                for (size_t j = 0, nsize = Chart.RawNoteDatas.size(); j < nsize; ++j) {
                    if (Chart.RawNoteDatas[j].AbsTime >= Chart.BranchDatas[i].StartMs) { continue; }
                    if (Chart.RawNoteDatas[j].IsBranch != Chart.NowBranchFlag && Chart.RawNoteDatas[j].IsBranch != BranchType::Null) {
                        Chart.RawNoteDatas[j].HitFlag = true;
                        Chart.RawNoteDatas[j].IsBranch = BranchType::NotDisplay;
                    }
                    else if (Chart.RawNoteDatas[j].IsBranch == Chart.NowBranchFlag) {
                        Chart.RawNoteDatas[j].IsBranch = BranchType::Null;
                    }
                }
                BranchChange(Chart.BranchDatas[i]);
                Chart.BranchDatas[i].BranchFlag = false;
                Chart.BranchDatas[i].Start = false;
                Chart.BranchAnimationTimer.Start();
            }
        }
    }

    if (IsMulti) {
        // 送信する判定情報は打撃ごとに作るので、前フレームの値を残さない
        Chart.Judge[0].NoteType = '\0';
        Chart.Judge[0].HitJudge = JudgeType::None;
    }
    else {
        if (Config.TrainingMode && !Chart.IsDanMode()) {
            if (!Chart.NowTime.IsRunning()) {
#ifndef __ANDROID__
                // 小節移動のキー (PageUp: 先へ / PageDown: 前へ) を押し続けると、太鼓さん次郎のようにだんだん速く進む。
                // 押してから 0.4 秒後に 6 小節/秒で動き始め、1 秒ごとに 14 小節/秒ずつ速くする (最大 60 小節/秒)
                {
                    const auto now = gameclock::Now();
                    const int dir = __gotkeyboardinput[VK_PRIOR] ? 1 : __gotkeyboardinput[VK_NEXT] ? -1 : 0;
                    if (dir != Training.HoldDir) {
                        Training.HoldDir = dir;
                        Training.HoldStart = Training.HoldLast = now;
                        Training.HoldAccum = 0;
                        Training.HoldRate = 0;
                        Training.BarlineMoveTime = 0.05;
                    }
                    else if (dir != 0) {
                        const double held = std::chrono::duration<double>(now - Training.HoldStart).count();
                        const double dt = std::min(std::chrono::duration<double>(now - Training.HoldLast).count(), 0.1);
                        Training.HoldLast = now;
                        if (held > 0.4) {
                            Training.HoldRate = std::min(6.0 + 14.0 * (held - 0.4), 60.0);
                            Training.HoldAccum = std::min(Training.HoldAccum + Training.HoldRate * dt, 16.0);
                        }
                    }
                }
#endif
                if (!Training.BarlineMoveTimer.IsRunning()) {

                    // steps 小節だけ進める (端に着いたらそこで止める)。動いた時だけ移動の動きを始める
                    auto MoveInputProc = [&](bool direction, int steps = 1) {
                        bool moved = false;
                        for (int i = 0; i < steps; ++i) {
                            if (direction) {
                                if (Training.BarlineIndex >= Chart.AllBarlineCount) { break; }
                                auto find = std::ranges::find_if(std::next(
                                    Chart.RawNoteDatas.begin() + Training.NoteDataIndex),
                                    Chart.RawNoteDatas.end(),
                                    &NoteData::BarlineDisplay);
                                if (find == Chart.RawNoteDatas.end()) { break; }
                                Training.NoteDataIndex = std::distance(Chart.RawNoteDatas.begin(), find);
                                ++Training.BarlineIndex;
                            }
                            else {
                                if (Training.BarlineIndex == 0) { break; }
                                auto find = std::ranges::find_if(std::reverse_iterator(
                                    Chart.RawNoteDatas.begin() + Training.NoteDataIndex),
                                    Chart.RawNoteDatas.rend(),
                                    &NoteData::BarlineDisplay);
                                if (find == Chart.RawNoteDatas.rend()) { break; }
                                Training.NoteDataIndex = std::distance(Chart.RawNoteDatas.begin(), std::prev(find.base()));
                                --Training.BarlineIndex;
                            }
                            moved = true;
                        }
                        if (moved) {
                            Training.MemNowTime = NowTime;
                            Training.BarlineMoveTimer.Start();
                        }
                        };

                    auto WarpInputProc = [&](bool direction) {
                        if (direction) {
                            auto find = std::ranges::find_if(Chart.RawNoteDatas.begin(),
                                Chart.RawNoteDatas.end(),
                                &NoteData::BarlineDisplay);
                            if (find != Chart.RawNoteDatas.end()) {
                                Training.NoteDataIndex = std::distance(
                                    Chart.RawNoteDatas.begin(), find);
                                Training.BarlineIndex = 0;
                                Training.MemNowTime = NowTime;
                                Training.BarlineMoveTimer.Start();
                            }
                        }
                        else {
                            auto find = std::ranges::find_if(Chart.RawNoteDatas.rbegin(),
                                Chart.RawNoteDatas.rend(),
                                &NoteData::BarlineDisplay);
                            if (find != Chart.RawNoteDatas.rend()) {
                                Training.NoteDataIndex = std::distance(
                                    Chart.RawNoteDatas.begin(), std::prev(find.base()));
                                Training.BarlineIndex = Chart.AllBarlineCount;
                                Training.MemNowTime = NowTime;
                                Training.BarlineMoveTimer.Start();

                            }
                        }
                        };

                    auto StartInputProc = [&] {
#ifndef __ANDROID__
                        // 再開に使った打鍵を演奏の打撃として二重に扱わない
                        SkipKeyEvents = true;
                        LastHitTick = NowTick;
#endif
                        Chart.NowTime.Start();
                        if (Chart.SongBlankTime < NowTime
                            && Training.BarlineIndex > 0
                            && Training.BarlineIndex < Chart.AllBarlineCount) {
                            Chart.SongData.SetCurrent(NowTime - Chart.SongBlankTime);
                            Chart.SongData.Play(false);
                        }
                        };

                    auto BranchChangeProc = [&](bool direction) {
                        if (!Chart.IsBranchChart()) { return; }
                        if (direction) {
                            Chart.NowBranchFlag = (Chart.NowBranchFlag < BranchType::Master)
                                ? (BranchType)((int)Chart.NowBranchFlag + 1)
                                : BranchType::Master;
                        }
                        else {
                            Chart.NowBranchFlag = (Chart.NowBranchFlag > BranchType::Normal)
                                ? (BranchType)((int)Chart.NowBranchFlag - 1)
                                : BranchType::Normal;
                        }
                        Training.MemBranchFlag = Chart.NowBranchFlag;
                        };

#ifndef __ANDROID__
                    // 押した瞬間に 1 小節。押し続けている間は上で決めた速さで進める (速いほど移動の動きを短くする)
                    Input::GetInstance().HitKeyProcess(VK_NEXT, KeyState::Down, [&] { MoveInputProc(false); });
                    Input::GetInstance().HitKeyProcess(VK_PRIOR, KeyState::Down, [&] { MoveInputProc(true); });
                    if (Training.HoldDir != 0 && Training.HoldAccum >= 1.0) {
                        const int steps = (int)Training.HoldAccum;
                        Training.HoldAccum -= steps;
                        Training.BarlineMoveTime = std::clamp(0.6 / std::max(Training.HoldRate, 1.0), 0.01, 0.05);
                        MoveInputProc(Training.HoldDir > 0, steps);
                    }
                    Input::GetInstance().HitKeyProcess(VK_DOWN, KeyState::Down, [&] { BranchChangeProc(false); });
                    Input::GetInstance().HitKeyProcess(VK_UP, KeyState::Down, [&] { BranchChangeProc(true); });
                    Input::GetInstance().HitKeyProcess(VK_END, KeyState::Down, [&] { WarpInputProc(false); });
                    Input::GetInstance().HitKeyProcess(VK_HOME, KeyState::Down, [&] { WarpInputProc(true); });

                    Input::GetInstance().HitKeyesProcess(Config.DonInputLeft, KeyState::Down, StartInputProc);
                    Input::GetInstance().HitKeyesProcess(Config.DonInputRight, KeyState::Down, StartInputProc);
                    Input::GetInstance().HitKeyProcess(VK_SPACE, KeyState::Down, StartInputProc);
                    Input::GetInstance().HitKeyProcess(VK_RETURN, KeyState::Down, StartInputProc);
#else
                    Touch.Process(TouchType::RightKa, [&] { MoveInputProc(false); });
                    Touch.Process(TouchType::LeftKa, [&] { MoveInputProc(true); });
                    Touch.Process(TouchType::Don, StartInputProc);
#endif
                }

                else {
                    const double MoveTime = Training.BarlineMoveTimer.GetElapsed().Second();
                    double Rate = GetEasingRate(MoveTime / Training.BarlineMoveTime,
                        ease::Base::In, ease::Line::Linear);
                    Training.Offset = std::lerp(Training.MemNowTime,
                        Chart.RawNoteDatas[Training.NoteDataIndex].AbsTime,
                        Rate);
                    if (Rate >= 1.0) {
                        Training.BarlineMoveTimer.Reset();
                    }
                }
            }
        }

        if (Dan.Active) {
            UpdateDanExams(false);
            // 次の曲を演奏中に非同期で先読みし、曲間の待ち時間を減らす
            const size_t next = Dan.SongIndex + 1;
            if (Chart.NowTime.IsRunning() && !Dan.Failed && next < Dan.Course.DanSongs.size() && Dan.NextSongIndex != next) {
                Dan.NextSongIndex = next;
                ((void)0);
                Dan.NextSong.LoadAsync(PathToU8(Dan.Course.DanSongs[next].WavePath));
            }
        }

        auto BackInputProc = [&] {
            Training.Init();
            Dan.Reset();
			Chart.Init(true);
            NowScene = PrevScene;
            };
        auto ReLoadInputProc = [&] {
            if (Chart.IsDanMode()) { return; }
            NowScene = Scene::Loading;
            };

#ifndef __ANDROID__
        if (!Config.PauseDisplay && !Exporting()) {
            Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, BackInputProc);
            Input::GetInstance().HitKeyProcess(VK_TAB, KeyState::Down, ReLoadInputProc);
        }
        // 譜面制作のテストプレイ: F1 でオートプレイと通常のプレイをその場で切り替える
        if (Editor.Testing && !Calib.Active) {
            Input::GetInstance().HitKeyProcess(VK_F1, KeyState::Down, [&] {
                Config.AutoPlay = !Config.AutoPlay;
                PlayHitSe(1);
                });
        }
#else
        Touch.Process(TouchType::Other, BackInputProc, Skin.Base->Playing.Image.Back);
        if (!Config.PauseDisplay) { Touch.Process(TouchType::Other, ReLoadInputProc, Skin.Base->Playing.Image.Pause); }
#endif
    }

    bool emphasizeHit=false;
    auto JudgeNote = [&](double nowtime, char type, int hitLane=-1) {
        emphasizeHit=false;

        auto& Judge = Chart.Judge[0];
        size_t rollcount = 0;
        size_t ballooncount = 0;
        NoteData* balloondata = nullptr;

        bool NextImage = false;

        for (auto&& data : Chart.JudgementNotes(nowtime, Config.JudgeBad + std::max(0.0, -Config.JudgeOffset))) {

            bool NoteBranch = data.IsBranch == Chart.NowBranchFlag || data.IsBranch == BranchType::Null;

            if (!NoteBranch) {
                continue;
            }
            if (data.HitFlag) {
                continue;
            }
            // 次郎形式: ドン・カッは、書かれた順で今判定する音符だけを叩ける
            if (Config.JiroChartMode && data.NoteType >= '1' && data.NoteType <= '4' && data.BigNoteTime == 0 && &data != JiroCursorNote()) {
                continue;
            }

            if (data.RollFlag == 1) {
                ++rollcount;
                NextImage = data.NoteType == '6';
            }

            if (data.BalloonFlag == 1) {
                balloondata = &data;
            }

            if (data.BigNoteTime != 0) {
                if (Config.JudgeGood < nowtime - data.BigNoteTime) {
                    data.NoteType -= 2;
                }
                nowtime = data.BigNoteTime;
            }

            const double _HitError = (data.AbsTime - nowtime) + Config.JudgeOffset;
            const bool GoodHit =
                _HitError > -Config.JudgeGood && _HitError < Config.JudgeGood;
            const bool OkHit =
                _HitError > -Config.JudgeOk && _HitError < Config.JudgeOk;
            const bool BadHit =
                _HitError > -Config.JudgeBad && _HitError < Config.JudgeBad;
            bool TypeMatch = type == data.NoteType;

            switch (data.NoteType) {
            case '3':
            case '4':
                TypeMatch = type == data.NoteType - 2;
                break;
            }

            if (!(BadHit && TypeMatch)) { continue; }

            switch (data.NoteType) {
            case '3':
            case '4':
                if(data.BigNoteTime==0) { data.BigNoteTime=nowtime;data.BigNoteLane=static_cast<int8_t>(hitLane);return; }
                if(hitLane<0 || hitLane==data.BigNoteLane) return;
                emphasizeHit=true;
                break;
            }
            if (GoodHit) {
                HitNote[0].Add(HitNoteData(data.NoteType, JudgeType::Good));
                Judge.Hit(JudgeType::Good, Chart.AddScore, type);
            }
            else if (OkHit) {
                HitNote[0].Add(HitNoteData(data.NoteType, JudgeType::Ok));
                Judge.Hit(JudgeType::Ok, Chart.AddScore, type);
            }
            else if (BadHit) {
                HitNote[0].Add(HitNoteData('\0', JudgeType::Bad));
                Judge.Hit(JudgeType::Bad, 0, type);
            }
            RecordHitError(-_HitError);     // _HitError は「早いほど正」なので符号を逆にして「遅いほど正」にする

            data.HitFlag = true;
            data.FullComboHit = GoodHit || OkHit;
            data.NoteType = '\0';

            return;
        }

        if (rollcount > 0) {
            HitNote[0].Add(HitNoteData(NextImage ? '6' : '5', JudgeType::Roll));
            Judge.Hit(JudgeType::Roll, 100, NextImage ? '6' : '5');
            if (Chart.RollViewEndTimer.IsRunning() && Chart.Judge[0].Rolls.IsEnd) {
                Chart.Judge[0].Rolls.IsEnd = false;
                Chart.Judge[0].Rolls.NowCount = 0;
                Chart.RollViewEndTimer.Reset();
            }
            Chart.Judge[0].Rolls.NowCount++;
        }

        if (type == '1' && balloondata != nullptr) {
            --balloondata->BalloonCount;
            Chart.Judge[0].Rolls.NowCount = balloondata->BalloonCount;
            Chart.RollViewEndTimer.Reset();
            Judge.Hit(JudgeType::Roll, 100, '\0');
            if (balloondata->BalloonCount <= 0) {
                PlayHitSe(2);
                HitNote[0].Add(HitNoteData('3', JudgeType::Roll));
                balloondata->NoteType = '0';
                balloondata->HitFlag = true;
                balloondata->BalloonFlag = 2;
                Judge.NoteType = '3';
            }
        }
        };

    if (Chart.RollViewEndTimer.GetElapsed().Second() > Chart.RollViewEndTime) {
        for (auto&& judge : Chart.Judge) {
            judge.Rolls.NowCount = 0;
            judge.Rolls.IsEnd = false;
        }
        Chart.RollViewEndTimer.Reset();
    }

    // lane は HitType の DonLeft/KaLeft/DonRight/KaRight (= MiniTaikoFlash の添字)
    // late: この処理の見逃しの判定より後に判定した打撃
    auto HitLane = [&](int lane, double hittime, bool late = false) {
        ReplayRecordHit(NowTime, hittime, lane, late);
        const bool don = (lane % 2) == 0;
        Chart.Judge[0].HitJudge = JudgeType::None;
        Chart.Judge[0].NoteType = '\0';

        MiniTaikoFlash[lane].Start();
        JudgeNote(hittime, don ? '1' : '2',lane);
        PlayHitSe(don ? 0 : 1,emphasizeHit);
        HitAction((HitType)lane);
        };
    // リプレイの、この処理で判定する打撃
    auto ReplayHitLanes = [&](bool late) {
        const auto* hits = ReplayHits();
        if (!hits || !Chart.NowTime.IsRunning()) { return; }
        for (; Replay.Next < hits->size(); ++Replay.Next) {
            const auto& hit = (*hits)[Replay.Next];
            if (hit.Proc > NowTime || (!late && (hit.Lane & replay::LateFlag) != 0)) { break; }
#ifndef __ANDROID__
            Recorder.Shift = (hit.At - ClockTime) / (Chart.SongSpeed * 1000.0);     // 動画の音は叩いた時刻に置く
#endif
            HitLane(hit.Lane & 3, hit.At);
        }
#ifndef __ANDROID__
        Recorder.Shift = 0;
#endif
    };
    ReplayHitLanes(false);

#ifndef __ANDROID__
    // 見逃し判定より先に、押した瞬間の時刻で判定する (描画待ちで遅れた分だけ判定が遅れない)
    if (RawKeyboard::GetInstance().IsActive() && Chart.NowTime.IsRunning() && !Config.AutoPlay && !SkipKeyEvents && !Replay.Playing) {
        const std::vector<int>* lanes[4] = { &Config.DonInputLeft, &Config.KaInputLeft, &Config.DonInputRight, &Config.KaInputRight };
        for (const auto& e : KeyEvents) {
            if (!e.Down) { continue; }
            // 前フレーム以前の打鍵 (ロード中など) は前フレーム時刻に丸める
            const int64_t tick = std::max(e.Time, LastHitTick);
            const double hittime = NowTime - RawKeyboard::TicksToMs(NowTick - tick) * Chart.SongSpeed;
            for (int lane = 0; lane < 4; ++lane) {
                if (std::ranges::find(*lanes[lane], (int)e.VKey) != lanes[lane]->end()) {
                    HitLane(lane, hittime);
                }
            }
        }
    }
    LastHitTick = NowTick;
#endif

    if (Config.JiroChartMode && Chart.NowTime.IsRunning()) {
        JiroPassNotes(NowTime);
    }

    for (auto&& data : Chart.JudgementNotes(NowTime, ScanWindow)) {

        bool NoteBranch = data.IsBranch == Chart.NowBranchFlag || data.IsBranch == BranchType::Null;
        bool HitFlag = data.AbsTime < NowTime;

        if (data.Section && HitFlag) {
            data.Section = false;
            Chart.Judge[0].Branch.Init();
        }

        if (!NoteBranch) { continue; }
        if (data.LevelHold && HitFlag) {
            Chart.LevelHold = true;
        }
        if (data.GoGoStart && HitFlag) {
            Chart.NowGoGo = true;
        }
        if (data.GoGoEnd && HitFlag) {
            Chart.NowGoGo = false;
        }

        if (data.AbsTime - Config.JudgeBad > NowTime) { continue; }
        if (data.HitFlag) { continue; }

        const double _HitError = (data.AbsTime - NowTime) + Config.JudgeOffset;
        const bool BadHit = _HitError > -Config.JudgeBad && _HitError < Config.JudgeBad;

        if (data.BigNoteTime != 0 && Config.JudgeGood < NowTime - data.BigNoteTime) {
            JudgeNote(NowTime, data.NoteType - 2);
        }

        if (!data.HitFlag &&
            !AutoHits &&
            !Config.JiroChartMode &&       // 次郎形式の見逃しは JiroPassNotes で書かれた順に判定する
            (data.NoteType >= '1' && data.NoteType <= '4') &&
            data.BigNoteTime == 0 &&
            _HitError < -Config.JudgeBad) {
            Chart.Judge[0].Hit(JudgeType::Bad, 0, '\0');
            HitAction(HitType::Empty);
            data.HitFlag = true;
        }

        if ((data.NoteType >= '5' && data.NoteType <= '6') &&
            HitFlag) {
            data.RollFlag = 1;
            if (data.RollEndTime < NowTime) {
                data.RollFlag = 2;
                data.HitFlag = true;
                Chart.Judge[0].Rolls.IsEnd = true;
                Chart.RollViewEndTimer.Start();
            }
        }

        if ((data.NoteType == '7' || data.NoteType == '9') &&
            HitFlag) {
            data.BalloonFlag = 1;
            if (data.RollEndTime < NowTime) {
                data.BalloonFlag = 2;
                data.HitFlag = true;
                Chart.Judge[0].Rolls.NowCount = 0;
            }
        }
    }

    if (Chart.NowTime.IsRunning()) {
        if (Config.AutoPlay) {

            size_t RollCount = 0;
            NoteData* BalloonData = nullptr;
            bool NextImage = false;

            for (auto&& data : Chart.JudgementNotes(NowTime, ScanWindow)) {

                bool NoteBranch = data.IsBranch == Chart.NowBranchFlag || data.IsBranch == BranchType::Null;
                bool HitFlag = data.AbsTime < NowTime;
                bool IsHitNote = (data.NoteType >= '1' && data.NoteType <= '4');

                if (data.Section && HitFlag) {
                    data.Section = false;
                    Chart.Judge[0].Branch.Init();
                }

                if (!NoteBranch) {
                    continue;
                }

                if (data.RollFlag == 1) {
                    ++RollCount;
                    NextImage = data.NoteType == '6';
                }

                if (data.BalloonFlag == 1) {
                    BalloonData = &data;
                }

                if (HitFlag && !data.HitFlag && IsHitNote) {
                    data.FullComboHit = true;
                    HitNote[0].Add(HitNoteData(data.NoteType, JudgeType::Good));
                    Chart.Judge[0].Hit(JudgeType::Good, 0, data.NoteType);
                    switch (data.NoteType) {
                    case '1':
                        PlayHitSe(0);
                        MiniTaikoFlash[0 + Chart.AutoPlayLR * 2].Start();
                        Chart.AutoPlayLR = !Chart.AutoPlayLR;
                        HitAction((HitType)(0 + Chart.AutoPlayLR * 2));
                        break;
                    case '2':
                        PlayHitSe(1);
                        MiniTaikoFlash[1 + Chart.AutoPlayLR * 2].Start();
                        Chart.AutoPlayLR = !Chart.AutoPlayLR;
                        HitAction((HitType)(1 + Chart.AutoPlayLR * 2));
                        break;
                    case '3':
                        PlayHitSe(0,true);
                        MiniTaikoFlash[0].Start();
                        MiniTaikoFlash[2].Start();
                        HitAction(HitType::DonBig);
                        break;
                    case '4':
                        PlayHitSe(1,true);
                        MiniTaikoFlash[1].Start();
                        MiniTaikoFlash[3].Start();
                        HitAction(HitType::KaBig);
                        break;
                    }
                    data.NoteType = '\0';
                    data.HitFlag = true;
                }
            }

            if (RollCount > 0 && !Chart.WaitRollTime.IsRunning()) {
                PlayHitSe(0);
                if (Chart.RollViewEndTimer.IsRunning() && Chart.Judge[0].Rolls.IsEnd) {
                    for (auto&& judge : Chart.Judge) {
                        judge.Rolls.NowCount = 0;
                        judge.Rolls.IsEnd = false;
                    }
                    Chart.RollViewEndTimer.Reset();
                }
                Chart.AutoPlayLR = !Chart.AutoPlayLR;
                Chart.Judge[0].Roll++;
                Chart.Judge[0].Branch.Roll++;
                Chart.Judge[0].Rolls.NowCount++;
                HitNote[0].Add(HitNoteData(NextImage ? '6' : '5', JudgeType::Roll));
                Chart.WaitRollTime.Start();
                HitAction((HitType)(0 + Chart.AutoPlayLR * 2));
                Chart.Judge[0].NoteType = NextImage ? '6' : '5';
            }
            if (BalloonData != nullptr && !Chart.WaitRollTime.IsRunning()) {
                PlayHitSe(0);
                Chart.AutoPlayLR = !Chart.AutoPlayLR;
                Chart.Judge[0].Roll++;
                Chart.Judge[0].Branch.Roll++;
                --BalloonData->BalloonCount;
                Chart.Judge[0].Rolls.NowCount = BalloonData->BalloonCount;
                Chart.RollViewEndTimer.Reset();
                Chart.WaitRollTime.Start();
                HitAction((HitType)(0 + Chart.AutoPlayLR * 2));
                if (BalloonData->BalloonCount <= 0) {
                    PlayHitSe(2);
                    HitNote[0].Add(HitNoteData('3', JudgeType::Roll));
                    BalloonData->NoteType = '0';
                    BalloonData->HitFlag = true;
                    BalloonData->BalloonFlag = 2;
                    Chart.Judge[0].NoteType = '3';
                }
            }
            if (Chart.WaitRollTime.GetElapsed().Second() > 1.0 / Config.RollSpeed) {
                Chart.WaitRollTime.Reset();
            }
        }
        else if (Replay.Playing) { ReplayHitLanes(true); }
        else {
#ifndef __ANDROID__
            // Raw Input 有効時は判定済みなので、メニュー用のキー状態だけ更新する
            // Raw Input のイベントが一度も届いていない環境 (他のウィンドウに奪われている等) では、ウィンドウのキー入力で判定する
            const bool raw = RawKeyboard::GetInstance().IsActive() && RawEventsSeen;
            auto LegacyHit = [&](int lane) {
                if (raw) { return; }
                LegacyHitTick = RawKeyboard::Now();
                HitLane(lane, NowTime, true);
            };
            Input::GetInstance().HitKeyesProcess(Config.DonInputLeft, KeyState::Down, [&] { LegacyHit((int)HitType::DonLeft); });
            Input::GetInstance().HitKeyesProcess(Config.KaInputLeft, KeyState::Down, [&] { LegacyHit((int)HitType::KaLeft); });
            Input::GetInstance().HitKeyesProcess(Config.DonInputRight, KeyState::Down, [&] { LegacyHit((int)HitType::DonRight); });
            Input::GetInstance().HitKeyesProcess(Config.KaInputRight, KeyState::Down, [&] { LegacyHit((int)HitType::KaRight); });
#else
            Touch.Process(TouchType::LeftDon, [&] { HitLane((int)HitType::DonLeft, NowTime, true); });
            Touch.Process(TouchType::LeftKa, [&] { HitLane((int)HitType::KaLeft, NowTime, true); });
            Touch.Process(TouchType::RightDon, [&] { HitLane((int)HitType::DonRight, NowTime, true); });
            Touch.Process(TouchType::RightKa, [&] { HitLane((int)HitType::KaRight, NowTime, true); });
#endif
        }
    }
    if (Chart.NowTime.IsRunning()) { Replay.LastProc = NowTime; }
}
