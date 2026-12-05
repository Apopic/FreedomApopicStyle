// 音声の出力 (Windows と Android で共通: miniaudio)。出力のスレッドから共有のミキサー (Platform/Audio.cpp) を呼ぶ。
// Windows は WASAPI (排他モード、または IAudioClient3 の低遅延の共有モード)、Android は AAudio (低遅延・排他を優先、
// 使えなければ OpenSL ES)。サンプリングレートは機器の本来の値で開き、ミキサーをそれに合わせる (途中で変換しない)。
// 既定の出力機器が変わった時の付け替えは miniaudio が行う。
#include "Audio.hpp"
#include "AudioMixer.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_DSOUND
#define MA_NO_WINMM
#define MA_NO_JACK
#define MA_NO_SDL
#define MA_NO_NULL
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

namespace snd {
    namespace {
        ma_context Context;
        ma_device Device;
        bool ContextReady = false, DeviceReady = false;
        DeviceOptions Options;
        std::mutex DescriptionLock;
        std::string Description;
        std::atomic_bool Stopping = false, Restarting = false;

        void OnData(ma_device*, void* output, const void*, ma_uint32 frames) {
            mixer::Render(static_cast<float*>(output), (int)frames);
        }
        bool Open(bool exclusive);
        void Close() {
            if (DeviceReady) {
                Stopping = true;
                ma_device_uninit(&Device);
                Stopping = false;
                DeviceReady = false;
            }
        }
        // 出力が思いがけず止まった (機器を抜いた・付け替えに失敗した): 通知のスレッドの中では開き直せないので別のスレッドで
        void OnNotification(const ma_device_notification* n) {
            if (n->type != ma_device_notification_type_stopped || Stopping || Restarting.exchange(true)) { return; }
            std::thread([] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                Close();
                if (!Open(Options.Exclusive)) { Open(false); }
                Restarting = false;
            }).detach();
        }
        void Describe() {
            const ma_uint32 rate = Device.playback.internalSampleRate;
            const ma_uint32 period = Device.playback.internalPeriodSizeInFrames;
            const bool exclusive = Device.playback.shareMode == ma_share_mode_exclusive;
            char text[160];
            std::snprintf(text, sizeof(text), "%s %s %uHz %.1fms", ma_get_backend_name(Context.backend), exclusive ? "排他" : "共有",
                (unsigned)rate, rate > 0 ? period * 1000.0 / rate : 0.0);
            std::lock_guard lock(DescriptionLock);
            Description = text;
        }
        bool Open(bool exclusive) {
            ma_device_config c = ma_device_config_init(ma_device_type_playback);
            c.playback.format = ma_format_f32;
            c.playback.channels = 2;
            c.playback.shareMode = exclusive ? ma_share_mode_exclusive : ma_share_mode_shared;
            c.sampleRate = 0;                                   // 機器の本来のレート (変換が入らず遅れが小さい)
            c.performanceProfile = ma_performance_profile_low_latency;
            // 指定のバッファの大きさ (指定のレートでの値) を周期にする。0 なら機器が許す最小
            c.periodSizeInMilliseconds = Options.BufferFrames > 0 && Options.Rate > 0 ? (ma_uint32)(std::max)(1, Options.BufferFrames * 1000 / Options.Rate) : 0;
            c.periods = 2;
            c.dataCallback = &OnData;
            c.notificationCallback = &OnNotification;
            c.noClip = MA_FALSE;
            c.wasapi.usage = ma_wasapi_usage_pro_audio;         // MMCSS の Pro Audio (音声のスレッドを優先する)
            c.wasapi.noAutoConvertSRC = MA_TRUE;
            c.wasapi.noDefaultQualitySRC = MA_TRUE;
            c.aaudio.usage = ma_aaudio_usage_game;
            c.aaudio.contentType = ma_aaudio_content_type_sonification;
            if (ma_device_init(&Context, &c, &Device) != MA_SUCCESS) { return false; }
            DeviceReady = true;
            mixer::SetOutputRate((int)Device.sampleRate);
            if (ma_device_start(&Device) != MA_SUCCESS) { Close(); return false; }
            Describe();
            return true;
        }
    }

    bool Init(const DeviceOptions& o) {
        if (DeviceReady) { return true; }
        Options = o;
        if (Options.Rate <= 0) { Options.Rate = 48000; }
        mixer::SetOutputRate(Options.Rate);
        if (!ContextReady) {
#ifdef _WIN32
            const ma_backend backends[] = { ma_backend_wasapi };
#elif defined(__ANDROID__)
            const ma_backend backends[] = { ma_backend_aaudio, ma_backend_opensl };
#else
            const ma_backend backends[] = { ma_backend_pulseaudio, ma_backend_alsa };
#endif
            ma_context_config cc = ma_context_config_init();
            cc.threadPriority = ma_thread_priority_realtime;
            if (ma_context_init(backends, (ma_uint32)(sizeof(backends) / sizeof(backends[0])), &cc, &Context) != MA_SUCCESS) { return false; }
            ContextReady = true;
        }
        // 排他を頼まれたら排他 → 共有の順に試す
        return (Options.Exclusive && Open(true)) || Open(false);
    }
    void Shutdown() {
        Close();
        if (ContextReady) { ma_context_uninit(&Context); ContextReady = false; }
        DeleteAll();
    }
    bool IsInit() { return DeviceReady; }
    int DeviceRate() { return mixer::OutputRate(); }
    const char* DeviceDescription() {
        static thread_local std::string copy;
        std::lock_guard lock(DescriptionLock);
        copy = Description;
        return copy.c_str();
    }
}
