// 演奏: 一時停止と、やり直し・中断の暗転
#include "../Game.hpp"

const GraphData& Game::PlayingPauseButton(int index) const {
    const auto& images = Skin.Base->Playing.Image;
    // 譜面制作のテストプレイ: 「テストを続ける / もう一度テスト / 編集に戻る」 (スキンに無ければ通常のボタン)
    if (Editor.Testing) {
        const GraphData& test = index == 0 ? images.PauseTestResume : index == 1 ? images.PauseTestRestart : images.PauseTestExit;
        if (HasImage(test)) { return test; }
    }
    return index == 0 ? images.PauseResume : index == 1 ? images.PauseRestart : images.PauseExit;
}

bool Game::EnterPlayingPause() {
    const auto now = gameclock::Now();
    if (!Config.PauseDisplay || IsMulti || PlayingPause.Active || NowScene != Scene::Playing || now < PlayingPauseNextAllowed) { return false; }
    PlayingPause = {};
    PlayingPause.Active = true;
    PlayingPause.StartedAt = now;
    auto stop = [&](gameclock::Timer& timer) {
        if (timer.IsRunning()) { PlayingPause.Timers.push_back(&timer); timer.Stop(); }
    };
    stop(Chart.NowTime); stop(Chart.BranchAnimationTimer); stop(Chart.WaitRollTime); stop(Chart.RollViewEndTimer);
    stop(Training.BarlineMoveTimer);
    for (auto& timer : MiniTaikoFlash) { stop(timer); }
    PlayingPause.SongWasPlaying = Chart.SongData.IsPlay();
    if (PlayingPause.SongWasPlaying) {
        PlayingPause.SongPosition = snd::PositionMs(Chart.SongData.Handle) - Chart.SongData.StartMilliseconds;
        Chart.SongData.Stop();
    }
    return true;
}

void Game::ResumePlayingPause() {
    if (!PlayingPause.Active) { return; }
    const auto now = gameclock::Now();
    const auto duration = now - PlayingPause.StartedAt;
    for (auto* timer : PlayingPause.Timers) { timer->Start(); }
    if (PlayingPause.SongWasPlaying) {
        Chart.SongData.SetCurrent(PlayingPause.SongPosition);
        Chart.SongData.Play(false);
    }
    if (SkinVoice.FullComboAt) { *SkinVoice.FullComboAt += duration; }
    if (SkinVoice.FullComboEndedAt) { *SkinVoice.FullComboEndedAt += duration; }
#ifndef __ANDROID__
    LastHitTick = RawKeyboard::Now();
#endif
    PlayingPause = {};
    PlayingPauseNextAllowed = now + std::chrono::seconds(3);
}

void Game::PlayingPauseSelect(int selection) {
    if (!PlayingPause.Active || PlayingBlackout.Kind != PlayingBlackoutKind::None) { return; }
    selection = (selection % 3 + 3) % 3;
    if (selection == PlayingPause.Selection) { return; }
    PlayingPause.Selection = selection;
    Skin.Base->SongSelect.SE.Ka.SetVolume(Config.SEVolume);
    Skin.Base->SongSelect.SE.Ka.Play();
}

void Game::BeginPlayingBlackout(PlayingBlackoutKind kind) {
    if (kind == PlayingBlackoutKind::None || PlayingBlackout.Kind != PlayingBlackoutKind::None || NowScene != Scene::Playing) { return; }
    PlayingBlackout = {};
    PlayingBlackout.Kind = kind;
    PlayingBlackout.StartedAt = gameclock::Now();
    if (Chart.NowTime.IsRunning()) { Chart.NowTime.Stop(); }
    Chart.SongData.Stop();
}

bool Game::UpdatePlayingBlackout() {
    if (PlayingBlackout.Kind == PlayingBlackoutKind::None) { return false; }
    // A completely black frame must actually be drawn before loading begins.
    if (!PlayingBlackout.FullBlackAt || gameclock::Now() - *PlayingBlackout.FullBlackAt < std::chrono::milliseconds(100)) { return true; }
    const auto kind = PlayingBlackout.Kind;
    PlayingBlackout.Kind = PlayingBlackoutKind::None;
    PlayingBlackout.HideLoading = true;
    PlayingPause = {};
    PlayingPauseNextAllowed = {};
    if (kind == PlayingBlackoutKind::Retry) {
        Training.Init();
        Dan.Reset();
        Chart.Init(true);
    }
    else { ++Dan.SongIndex; }
    NowScene = Scene::Loading;
    return true;
}

void Game::DrawPlayingBlackout() {
    if (PlayingBlackout.Kind == PlayingBlackoutKind::None) { return; }
    const float opacity = std::clamp(std::chrono::duration<float>(gameclock::Now() - PlayingBlackout.StartedAt).count() / 0.25f, 0.0f, 1.0f);
    gfx::SetBlend(gfx::Blend::Alpha, (int)(opacity * 255));
    gfx::Box((float)(0), (float)(0), (float)(Skin.Info.Resolution.X), (float)(Skin.Info.Resolution.Y), gfx::Rgb(0, 0, 0), true);
    gfx::SetBlend(gfx::Blend::None);
    if (opacity >= 1 && !PlayingBlackout.FullBlackAt) { PlayingBlackout.FullBlackAt = gameclock::Now(); }
}

void Game::PlayingPauseAction(int action) {
    if (!PlayingPause.Active || PlayingBlackout.Kind != PlayingBlackoutKind::None || action < 0 || action > 2) { return; }
    Skin.Base->SongSelect.SE.Don.SetVolume(Config.SEVolume);
    Skin.Base->SongSelect.SE.Don.Play();
    if (action == 0) { ResumePlayingPause(); return; }
    if (action == 1) { BeginPlayingBlackout(PlayingBlackoutKind::Retry); return; }
    PlayingPause = {};
    PlayingPauseNextAllowed = {};
    Training.Init();
    Dan.Reset();
    Chart.Init(true);
    NowScene = PrevScene;
}

bool Game::PlayingPauseProc() {
    if (IsMulti) {
        if (PlayingPause.Active) { ResumePlayingPause(); }
        return false;
    }
    if (PlayingPause.Active) {
#ifndef __ANDROID__
        auto& input = Input::GetInstance();
        input.HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { PlayingPauseAction(0); });
        input.HitKeyProcess(VK_TAB, KeyState::Down, [&] { PlayingPauseAction(0); });
        input.HitKeyProcess(VK_UP, KeyState::Down, [&] { PlayingPauseSelect(PlayingPause.Selection - 1); }, 0.15);
        input.HitKeyProcess(VK_DOWN, KeyState::Down, [&] { PlayingPauseSelect(PlayingPause.Selection + 1); }, 0.15);
        input.HitKeyProcess(VK_RETURN, KeyState::Down, [&] { PlayingPauseAction(PlayingPause.Selection); });
        // 演奏のキーは読み捨てる。ゲームパッドのボタンだけは、ドンで決定・カッで上下に動かせるようにする
        auto consume = [&](const std::vector<int>& keys, int action) {
            for (int key : keys) {
                if (key != VK_ESCAPE && key != VK_TAB && key != VK_UP && key != VK_DOWN && key != VK_RETURN) {
                    input.HitKeyProcess(key, KeyState::Down, [&] {
                        if (!gamepad::IsCode(key) || !PlayingPause.Active) { return; }
                        if (action == 0) { PlayingPauseAction(PlayingPause.Selection); }
                        else { PlayingPauseSelect(PlayingPause.Selection + action); }
                        });
                }
            }
        };
        consume(Config.DonInputLeft, 0); consume(Config.DonInputRight, 0); consume(Config.KaInputLeft, -1); consume(Config.KaInputRight, 1);
        LastHitTick = RawKeyboard::Now();
#endif
        if (PlayingPause.Active) {
            const auto pointer = ReadPointer();
            for (int i = 0; i < 3; ++i) {
                const auto& image = PlayingPauseButton(i);
                const UIRect r{ image.Pos.X - image.Size.Width * 0.5f, image.Pos.Y - image.Size.Height * 0.5f,
                    image.Pos.X + image.Size.Width * 0.5f, image.Pos.Y + image.Size.Height * 0.5f };
                if (r.Contains(pointer.X, pointer.Y)) {
                    if (pointer.Moved || pointer.LeftPressed) { PlayingPauseSelect(i); }
                    if (pointer.LeftPressed) { PlayingPauseAction(i); break; }
                }
            }
        }
        return true;
    }
    if (!Config.PauseDisplay) { return false; }
#ifndef __ANDROID__
    Input::GetInstance().HitKeyProcess(VK_TAB, KeyState::Down, [&] { EnterPlayingPause(); });
    Input::GetInstance().HitKeyProcess(VK_ESCAPE, KeyState::Down, [&] { EnterPlayingPause(); });
#else
    Touch.Process(TouchType::Other, [&] { EnterPlayingPause(); }, Skin.Base->Playing.Image.Pause);
#endif
    return PlayingPause.Active;
}

void Game::PlayingPauseDraw() {
    if (!PlayingPause.Active || IsMulti) { return; }
    auto& images = Skin.Base->Playing.Image;
    const float opacity = std::clamp(std::chrono::duration<float>(gameclock::Now() - PlayingPause.StartedAt).count() / 0.18f, 0.0f, 1.0f);
    gfx::SetBlend(gfx::Blend::Alpha, (int)(opacity * 255));
    images.PauseShade.Draw({});
    images.PausePanel.Draw({});
    for (int i = 0; i < 3; ++i) { const_cast<GraphData&>(PlayingPauseButton(i)).Draw({}); }
    const auto& button = PlayingPauseButton(PlayingPause.Selection);
    images.PauseCursor.Draw({button.Pos.X - images.PauseResume.Pos.X, button.Pos.Y - images.PauseResume.Pos.Y});
    gfx::SetBlend(gfx::Blend::None);
}
