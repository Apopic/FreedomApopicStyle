#include "../Game.hpp"

// ===================================================================== 演奏の音
void Game::PlaySongFrom(double ms) {
#ifndef __ANDROID__
    if (Recorder.Active) {
        const double at = RecorderSeconds(), pos = ms / 1000.0, speed = Chart.SongSpeed > 0 ? Chart.SongSpeed : 1.0;
        Recorder.SongStarted = true;
        Recorder.SongEnd = at + (snd::TotalMs(Chart.SongData.Handle) / 1000.0 - pos) / speed;
        Recorder.Songs.push_back({ Chart.SongData.FilePath, at, pos, speed, 1e9, rec::VolumeGain(Chart.OriginalData.SongVolume, Config.SongVolume) });
        return;
    }
#endif
    if (ReplaySilent()) { return; }
    Chart.SongData.SetCurrent(ms);
    Chart.SongData.Play(false);
}

bool Game::SongPlaying() const {
#ifndef __ANDROID__
    if (Recorder.Active) { return Recorder.SongStarted && RecorderSeconds() < Recorder.SongEnd; }
#endif
    // 早送りと移動の間は鳴らしていないので、鳴っているはずの位置で答える
    if (ReplaySilent()) {
        const double pos = ChartNowTime(1000) + Training.Offset - Chart.SongBlankTime;
        return pos >= 0 && pos < snd::TotalMs(Chart.SongData.Handle);
    }
    return Chart.SongData.IsPlay();
}

void Game::PlayPlayingSound(const SoundData& sound, [[maybe_unused]] float gain) {
#ifndef __ANDROID__
    if (Recorder.Active) {
        Recorder.Sounds.push_back({ std::max(0.0, RecorderSeconds() + Recorder.Shift), sound.FilePath, rec::VolumeGain(Chart.OriginalData.SeVolume, Config.SEVolume) * gain });
        Recorder.VoiceEnd = RecorderSeconds() + snd::TotalMs(sound.Handle) / 1000.0;
        return;
    }
#endif
    if (Replay.Seeking) { return; }
    sound.Play();
}

bool Game::VoicePlaying(const SoundData& sound) const {
#ifndef __ANDROID__
    if (Recorder.Active) { return RecorderSeconds() < Recorder.VoiceEnd; }
#endif
    return sound.IsPlay();
}

void Game::PlayHitSe(int kind, bool emphasized) {
    auto& se = Skin.Base->Playing.SE;
    const SoundData* big = kind == 0 ? &se.DonBig : kind == 1 ? &se.KaBig : nullptr;
    const bool dedicated = emphasized && big && big->Handle != -1;
    const auto& sound = dedicated ? *big : kind == 0 ? se.Don : kind == 1 ? se.Ka : se.Balloon;
    const bool layered = emphasized && kind < 2 && !dedicated;      // 専用の音が無い時は 2 つ重ねる
    PlayPlayingSound(sound, layered ? 2.0f : 1.0f);
    if (!layered || Exporting() || Replay.Seeking) { return; }
    const int layer = snd::Duplicate(sound.Handle);
    if (layer == -1) { return; }
    snd::SetVolume(layer, numeric::Cast<int>(std::clamp(Chart.OriginalData.SeVolume * Config.SEVolume * .0255, 0.0, 255.0)));
    snd::SetDeleteOnFinish(layer, true);
    snd::Play(layer, true);
}

#ifndef __ANDROID__
// ===================================================================== 書き出し
double Game::RecorderSeconds() const { return std::chrono::duration<double>(gameclock::Now() - Recorder.StartedAt).count(); }

void Game::RecorderStatus(std::string text, int seconds) {
    std::lock_guard lock(Recorder.StatusMutex);
    Recorder.Status = std::move(text);
    Recorder.StatusUntil = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
}

void Game::RecorderStart() {
    Recorder.SongStarted = false;
    if (Recorder.Active || !Replay.Playing || !Replay.Export) { return; }
    if (Recorder.Muxer.joinable()) { Recorder.Muxer.join(); }
    Replay.Export = false;      // 失敗したらふつうに再生する
    if (Verify.Active) {
        // 判定の確認: 動画は作らず、決まった時刻で進めるだけ
        Recorder.Fps = 60;
        Recorder.Sounds.clear();
        Recorder.Songs.clear();
        Recorder.SongEnd = Recorder.VoiceEnd = Recorder.Shift = 0;
        Recorder.ResultAt.reset();
        Recorder.Frame = 0;
        Recorder.Reading = 0;
        Recorder.BeganAt = std::chrono::steady_clock::now();
        gameclock::Set(gameclock::Now());
        Recorder.StartedAt = gameclock::Now();
        Recorder.Active = true;
        return;
    }
    Recorder.Ffmpeg = rec::FindFfmpeg(GetExecutablePath());
    if (Recorder.Ffmpeg.empty()) { RecorderStatus("ffmpeg が見つからないため書き出せません (設定の「動画とツール」から導入できます)"); gameclock::Release(); return; }
    Recorder.Width = gfx::LogicalWidth();
    Recorder.Height = gfx::LogicalHeight();
    Recorder.Fps = std::clamp(Config.RecordFps, 15, 240);
    Recorder.Format = rec::FindFormat(Config.RecordFormat).Ext;

    // 保存先: recordings/日時_曲名.形式
    std::error_code ec;
    const fs::path dir = GetExecutablePath() / "recordings";
    fs::create_directories(dir, ec);
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &now);
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
    std::string title = Replay.Source.Info.Title;
    for (char& c : title) { if (std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos || (unsigned char)c < 0x20) { c = '_'; } }
    if (title.size() > 60) {
        size_t end = 60;
        while (end > 0 && ((unsigned char)title[end] & 0xC0) == 0x80) { --end; }     // 文字の途中で切らない
        title.resize(end);
    }
    const std::string name = std::string(stamp) + (title.empty() ? "" : "_" + title);
    Recorder.OutPath = dir / U8ToPath(name + "." + Recorder.Format);
    Recorder.VideoPath = dir / U8ToPath(name + ".video.mp4");
    Recorder.AudioPath = dir / U8ToPath(name + ".wav");
    if (!Recorder.Video.Start(Recorder.Ffmpeg, Recorder.VideoPath, Recorder.Width, Recorder.Height, Recorder.Fps, true, Config.RecordCodec, std::clamp(Config.RecordCrf, 0, 51))) {
        RecorderStatus("ffmpeg を起動できませんでした");
        gameclock::Release();
        return;
    }
    Recorder.Sounds.clear();
    Recorder.Songs.clear();
    Recorder.SongEnd = Recorder.VoiceEnd = Recorder.Shift = 0;
    Recorder.ResultAt.reset();
    Recorder.Frame = 0;
    Recorder.Reading = 0;
    Recorder.BeganAt = std::chrono::steady_clock::now();
    Recorder.ShownAt = {};
    for (gfx::Image stale; gfx::TakeReadPixels(stale, true);) {}      // 前の書き出しの読み残しを捨てる
    gameclock::Set(gameclock::Now());       // 読み込みの終わりに止めてある
    Recorder.StartedAt = gameclock::Now();
    Recorder.Active = true;
}

void Game::RecorderReadFrame(bool wait) {
    gfx::Image frame;
    if (Recorder.Reading == 0 || !gfx::TakeReadPixels(frame, wait)) { return; }
    --Recorder.Reading;
    std::vector<uint8_t> pixels((size_t)Recorder.Width * Recorder.Height * 4);
    if (frame.W == Recorder.Width && frame.H == Recorder.Height) { std::memcpy(pixels.data(), frame.Pixels.data(), pixels.size()); }
    Recorder.Video.Push(std::move(pixels));
}

void Game::RecorderStep() {
    constexpr double ResultSeconds = 4.0;       // リザルトを映す長さ
    using namespace std::chrono;
    gameclock::Set(Recorder.StartedAt + duration_cast<gameclock::Steady::duration>(duration<double>((double)Recorder.Frame / Recorder.Fps)));
    ++Recorder.Frame;
    Proc();
    gfx::Clear();
    Draw();
    if (Recorder.Reading >= 3) { RecorderReadFrame(true); }
    if (gfx::ReadPixelsAsync(0, 0, Recorder.Width, Recorder.Height)) { ++Recorder.Reading; }
    RecorderReadFrame(false);

    // 画面には、実時間で決まった間隔でだけ出す (毎フレーム出すと垂直同期の速さまでしか進まない)
    const auto now = steady_clock::now();
    if (now - Recorder.ShownAt >= milliseconds(50)) {
        Recorder.ShownAt = now;
        RecorderOverlay();
        gfx::Present(false);
    }
    else { gfx::Submit(); }

    const bool cancel = (__gotkeyboardinput[VK_ESCAPE] & 1) != 0;
    const bool left = NowScene != Scene::Loading && NowScene != Scene::Playing && NowScene != Scene::Result;
    if (cancel || left || Recorder.Video.Broken()) {
        RecorderFinish(false);
        RecorderStatus(cancel ? "動画の書き出しをやめました" : "動画を書き出せませんでした (エンコーダ " + Config.RecordCodec + " が使えない時は、RecordCodec を libx264 にしてください)", 8);
        if (NowScene == Scene::Playing) {
            Training.Init();
            Dan.Reset();
            Chart.Init(true);
        }
        NowScene = PrevScene;
        Input::GetInstance().ResyncKeys();
        return;
    }
    if (NowScene == Scene::Result && MemScene == Scene::Result) {
        if (!Recorder.ResultAt) { Recorder.ResultAt = gameclock::Now(); }
        if (duration<double>(gameclock::Now() - *Recorder.ResultAt).count() >= ResultSeconds) {
            RecorderFinish(true);
            NowScene = PrevScene;
        }
    }
}

std::vector<float> Game::RecorderMix(const std::vector<RecorderState::Song>& songs, const std::vector<RecorderState::Sound>& sounds, double seconds) {
    auto load = [](const std::string& path) {
        rec::Pcm pcm;
        std::error_code ec;
        if (path.empty() || !fs::is_regular_file(U8ToPath(path), ec)) { return pcm; }
        if (const auto decoded = LoadAlignedPcm(path)) {
            pcm.Channels = decoded->Channels;
            pcm.Rate = decoded->Rate;
            pcm.Data = std::move(decoded->Samples);
        }
        return pcm;
    };
    std::vector<float> mix((size_t)std::max(1.0, seconds * rec::MixRate) * 2, 0.0f);
    for (const auto& song : songs) {
        rec::MixPcm(mix, load(song.Path), song.At, song.Pos, song.Speed, song.Gain, std::max(0.0, song.Until - song.At));
    }
    // 効果音: 同じ音が次に鳴ったら前の音は止める (全部を重ねると大きくなりすぎて曲が埋もれる)
    std::map<std::string, rec::Pcm> pcm;
    std::map<std::string, double> next;
    for (size_t i = sounds.size(); i-- > 0;) {
        const auto& s = sounds[i];
        auto it = pcm.find(s.Path);
        if (it == pcm.end()) { it = pcm.emplace(s.Path, load(s.Path)).first; }
        const auto n = next.find(s.Path);
        rec::MixPcm(mix, it->second, s.Time, 0.0, 1.0, s.Gain, n == next.end() ? 1e6 : std::max(0.0, n->second - s.Time));
        next[s.Path] = s.Time;
    }
    rec::LimitMixPeak(mix);
    return mix;
}

// 描くのを終えて、音を付けてまとめる (別スレッド)。save でなければ捨てる
void Game::RecorderFinish(bool save) {
    if (!Recorder.Active) { return; }
    if (Verify.Active) { Recorder.Active = false; gameclock::Release(); return; }
    while (Recorder.Reading > 0) {
        const size_t before = Recorder.Reading;
        RecorderReadFrame(true);
        if (Recorder.Reading == before) { break; }
    }
    Recorder.Duration = (double)Recorder.Frame / Recorder.Fps;
    Recorder.Active = false;
    gameclock::Release();
    if (Recorder.Muxer.joinable()) { Recorder.Muxer.join(); }
    Recorder.Muxing = true;
    if (save) { RecorderStatus("動画を仕上げています...", 3600); }
    Recorder.Muxer = std::thread([this, save] {
        bool ok = false;
        try {
            const bool video = Recorder.Video.Finish();
            std::error_code ec;
            if (save && video) {
                const auto mix = RecorderMix(Recorder.Songs, Recorder.Sounds, Recorder.Duration);
                ok = rec::WriteWav(Recorder.AudioPath, mix) && rec::Export(Recorder.Ffmpeg, Recorder.VideoPath, Recorder.AudioPath, 0.0, Recorder.OutPath, Recorder.Format);
            }
            fs::remove(Recorder.VideoPath, ec);
            fs::remove(Recorder.AudioPath, ec);
            if (save && !ok) { fs::remove(Recorder.OutPath, ec); }
            if (save) { RecorderStatus(ok ? "動画を書き出しました: recordings/" + PathToU8(Recorder.OutPath.filename()) : std::string("動画を書き出せませんでした"), 10); }
        }
        catch (...) { try { if (save) { RecorderStatus("動画を書き出せませんでした"); } } catch (...) {} }
        Recorder.Muxing = false;
    });
}

void Game::RecorderShutdown() {
    RecorderFinish(false);
    if (Recorder.Muxer.joinable()) { Recorder.Muxer.join(); }
}

void Game::RecorderOverlay() {
    const FontData& font = ConfigSmallFont();
    const float w = (float)Skin.Info.Resolution.X, h = (float)Skin.Info.Resolution.Y, lh = ConfigLineHeight();
    if (Recorder.Active) {
        // 進み具合: 今の曲の時刻 / 曲の終わり (段位は課題曲の数で分ける)
        double rate = 1.0;
        if (NowScene == Scene::Playing) {
            const double song = Chart.SongBlankTime + snd::TotalMs(Chart.SongData.Handle);
            rate = std::clamp(ChartNowTime(1000) / std::max({ Chart.SongBlankTime + 5000.0, song, 1.0 }), 0.0, 1.0);
        }
        else if (NowScene == Scene::Loading) { rate = 0; }
        if (Dan.Active && NowScene != Scene::Result && !Dan.Course.DanSongs.empty()) { rate = (rate + (double)Dan.SongIndex) / (double)Dan.Course.DanSongs.size(); }
        const double real = std::chrono::duration<double>(std::chrono::steady_clock::now() - Recorder.BeganAt).count();
        const double speed = real > 0.5 ? RecorderSeconds() / real : 0;
        const UIRect box{ w * 0.5f - 270.0f, h * 0.5f - lh * 2.2f, w * 0.5f + 270.0f, h * 0.5f + lh * 2.2f };
        UIBox(box, gfx::Rgb(16, 18, 28), 235);
        UIBox(box, gfx::Rgb(255, 200, 40), 255, false);
        UIText(font, w * 0.5f, box.T + lh * 0.95f, "動画に書き出しています (" + std::to_string((int)(rate * 100)) + "%" + (speed > 0 ? "・実時間の " + FormatNumber(speed, 1) + " 倍" : "") + ")", gfx::Rgb(255, 255, 255), 1);
        const UIRect bar{ box.L + 24.0f, h * 0.5f - 7.0f, box.R - 24.0f, h * 0.5f + 7.0f };
        UIBox(bar, gfx::Rgb(60, 64, 84), 255);
        UIBox({ bar.L, bar.T, bar.L + (bar.R - bar.L) * (float)rate, bar.B }, gfx::Rgb(214, 116, 20), 255);
        UIText(font, w * 0.5f, box.B - lh * 0.95f, "Esc でやめる", gfx::Rgb(165, 168, 180), 1);
        return;
    }
    std::lock_guard lock(Recorder.StatusMutex);
    if (!Recorder.Status.empty() && std::chrono::steady_clock::now() < Recorder.StatusUntil) {
        const std::string text = FitText(Recorder.Status, font.Handle, w - 32, false);
        const UIRect back{ 8.0f, h - lh * 1.5f, 24.0f + ConfigTextWidth(text.c_str()), h - 4.0f };
        UIBox(back, gfx::Rgb(0, 0, 0), 255);
        UIText(font, 16, (back.T + back.B) * 0.5f, text, gfx::Rgb(255, 220, 90));
    }
}
#endif
