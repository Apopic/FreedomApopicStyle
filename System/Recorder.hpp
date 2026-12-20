// Game member declarations. Outside the class, resolve the complete Game interface.
#if !defined(FAS_GAME_MEMBER_DECLARATIONS)
#include "../Game.hpp"
#else

    // ===================================================================== リプレイを動画に書き出す (Library/PlayRecorder.hpp)
    // 実時間では録らず、演奏画面の時計 (Library/GameClock.hpp) を 1 フレームずつ進めて描き、全部のフレームを ffmpeg に渡す。
    // PC が遅くてもコマ落ちせず、速ければ実時間より早く終わる。音は鳴らさず、曲と効果音の時刻を記録して WAV を作る
#ifndef __ANDROID__
    struct RecorderState {
        bool Active = false;
        rec::VideoWriter Video;
        fs::path Ffmpeg, VideoPath, AudioPath, OutPath;
        std::string Format;
        int Fps = 60, Width = 0, Height = 0;
        uint64_t Frame = 0;                     // 次に描くフレーム
        size_t Reading = 0;                     // GPU で読み出し中のフレーム
        gameclock::TimePoint StartedAt{};
        std::optional<gameclock::TimePoint> ResultAt;
        std::chrono::steady_clock::time_point ShownAt{}, BeganAt{};
        // 音 (動画の始まりからの秒)
        struct Sound { double Time; std::string Path; float Gain; };
        std::vector<Sound> Sounds;
        struct Song { std::string Path; double At, Pos, Speed, Until; float Gain; };
        std::vector<Song> Songs;                // 段位は課題曲ごと
        bool SongStarted = false;
        double SongEnd = 0, VoiceEnd = 0;
        double Shift = 0;                       // 今鳴らす音の、フレームの時刻からのずれ (叩いた時刻に合わせる)
        double Duration = 0;
        std::thread Muxer;
        std::atomic_bool Muxing = false;
        std::mutex StatusMutex;
        std::string Status;
        std::chrono::steady_clock::time_point StatusUntil{};
    } Recorder;

    bool Exporting() const { return Recorder.Active; }
    double RecorderSeconds() const;
    void RecorderStatus(std::string text, int seconds = 6);
    void RecorderStart();                       // 曲の始まり (段位の 2 曲目以降は続ける)
    void RecorderStep();                        // 1 フレーム進める (書き出し中は、ふだんのループの代わりにこれを繰り返す)
    void RecorderReadFrame(bool wait);
    void RecorderFinish(bool save);
    void RecorderShutdown();
    static std::vector<float> RecorderMix(const std::vector<RecorderState::Song>& songs, const std::vector<RecorderState::Sound>& sounds, double seconds);
    void RecorderOverlay();                     // 進み具合 (動画には入らない)
#else
    static constexpr bool Exporting() { return false; }
#endif
    // 演奏の音。書き出し中は鳴らさずに記録する
    void PlaySongFrom(double ms);
    bool SongPlaying() const;
    void PlayPlayingSound(const SoundData& sound, float gain = 1.0f);
    bool VoicePlaying(const SoundData& sound) const;
    void PlayHitSe(int kind, bool emphasized = false);      // 0 ドン 1 カッ 2 風船
#endif // FAS_GAME_MEMBER_DECLARATIONS
