// 音声の出力 (Windows と Android で共通: miniaudio)。出力のスレッドから共有のミキサー (Platform/Audio.cpp) を呼ぶ。
// Windows は WASAPI (排他モード、または IAudioClient3 の低遅延の共有モード)、Android は AAudio (低遅延・排他を優先、
// 使えなければ OpenSL ES)。サンプリングレートは機器の本来の値で開き、ミキサーをそれに合わせる (途中で変換しない)。
// 開く・見張る・開き直す・閉じるは、すべて 1 本の管理用スレッドで行う (機器の差し替えと終了がぶつからないように)。
// 音が途切れた時や、Windows で既定の出力機器が変わった時は、開けるまで試し続ける。
#include "Audio.hpp"
#include "AudioMixer.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#pragma comment(lib, "ole32.lib")
#elif defined(__ANDROID__)
#include <aaudio/AAudio.h>
#endif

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
        using Clock = std::chrono::steady_clock;
        constexpr auto WatchInterval = std::chrono::milliseconds(500);      // 見張る間隔・開けなかった時に試し直す間隔
        constexpr int64_t StallMs = 1500;                                   // これだけ音を求められなければ、止まったとみなす

        // Context・Device・DeviceReady・OpenedId は管理用スレッドだけが触る
        ma_context Context;
        ma_device Device;
        bool ContextReady = false, DeviceReady = false;
        DeviceOptions Options;

        std::thread Worker;
        std::mutex WorkerLock;
        std::condition_variable WorkerSignal;
        bool Running = false, Tried = false, Stopped = false;               // WorkerLock で守る
        std::atomic<int64_t> LastRenderMs{ 0 };
        std::mutex DescriptionLock;
        std::string Description;

        int64_t NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }

        void OnData(ma_device*, void* output, const void*, ma_uint32 frames) {
            LastRenderMs.store(NowMs(), std::memory_order_relaxed);
            mixer::Render(static_cast<float*>(output), (int)frames);
        }

#ifdef _WIN32
        using Microsoft::WRL::ComPtr;
        std::wstring OpenedId;      // 開いた時の既定の出力機器

        ComPtr<IMMDevice> DefaultEndpoint() {
            ComPtr<IMMDeviceEnumerator> enumerator;
            ComPtr<IMMDevice> device;
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) { return {}; }
            if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) { return {}; }
            return device;
        }
        std::wstring EndpointId(IMMDevice* device) {
            LPWSTR text = nullptr;
            if (!device || FAILED(device->GetId(&text)) || !text) { return {}; }
            std::wstring id = text;
            CoTaskMemFree(text);
            return id;
        }
        // 設定の BufferSize を、機器が受け付ける周期に直す。共有モードは機器の刻みの倍数でないと
        // miniaudio が低遅延の経路 (IAudioClient3) を使わないので、刻みに切り上げる
        ma_uint32 PeriodFrames(IMMDevice* device, bool exclusive) {
            const auto requested = (ma_uint32)(std::max)(Options.BufferFrames, 0);
            if (!device) { return requested; }
            ma_uint32 frames = requested;
            ComPtr<IAudioClient> client;
            WAVEFORMATEX* mix = nullptr;
            if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) || FAILED(client->GetMixFormat(&mix)) || !mix) { return requested; }
            if (exclusive) {
                REFERENCE_TIME def = 0, minimum = 0;
                if (SUCCEEDED(client->GetDevicePeriod(&def, &minimum))) {
                    frames = (std::max)(requested, (ma_uint32)std::ceil(minimum * (double)mix->nSamplesPerSec / 10000000.0));
                }
            }
            else {
                ComPtr<IAudioClient3> client3;
                UINT32 def = 0, step = 0, minimum = 0, maximum = 0;
                if (SUCCEEDED(client.As(&client3)) && SUCCEEDED(client3->GetSharedModeEnginePeriod(mix, &def, &step, &minimum, &maximum)) && step > 0) {
                    UINT32 want = requested > 0 ? (UINT32)std::llround((double)requested * mix->nSamplesPerSec / Options.Rate) : minimum;
                    want = std::clamp(want, minimum, maximum);
                    frames = (std::min)((want + step - 1) / step * step, maximum);
                }
            }
            CoTaskMemFree(mix);
            return frames;
        }
#elif defined(__ANDROID__)
        // バッファを機器の 1 回分 (バースト) の 2 倍まで縮める。付け替えた時も呼ぶ
        void ShrinkBuffer(ma_device* d) {
            if (d->pContext->backend != ma_backend_aaudio) { return; }
            auto* stream = (AAudioStream*)d->aaudio.pStreamPlayback;
            if (!stream) { return; }
            const int32_t burst = AAudioStream_getFramesPerBurst(stream);
            if (burst > 0) { AAudioStream_setBufferSizeInFrames(stream, (std::max)(burst * 2, (int32_t)Options.BufferFrames)); }
        }
#endif

        void Describe(ma_device* d) {
            const ma_uint32 rate = d->playback.internalSampleRate;
            ma_uint32 buffer = d->playback.internalPeriodSizeInFrames * (std::max)(d->playback.internalPeriods, (ma_uint32)1);
#ifdef _WIN32
            buffer = d->wasapi.actualBufferSizeInFramesPlayback;
#elif defined(__ANDROID__)
            if (d->pContext->backend == ma_backend_aaudio && d->aaudio.pStreamPlayback) {
                buffer = (ma_uint32)(std::max)(AAudioStream_getBufferSizeInFrames((AAudioStream*)d->aaudio.pStreamPlayback), 0);
            }
#endif
            char text[160];
            std::snprintf(text, sizeof(text), "%s %s %uHz %.1fms", ma_get_backend_name(d->pContext->backend),
                d->playback.shareMode == ma_share_mode_exclusive ? "排他" : "共有", (unsigned)rate, rate > 0 ? buffer * 1000.0 / rate : 0.0);
            std::lock_guard lock(DescriptionLock);
            Description = text;
        }
        void OnNotification(const ma_device_notification* n) {
            if (n->type == ma_device_notification_type_stopped) {
                { std::lock_guard lock(WorkerLock); Stopped = true; }
                WorkerSignal.notify_all();
            }
            else if (n->type == ma_device_notification_type_rerouted) {
#ifdef __ANDROID__
                ShrinkBuffer(n->pDevice);
#endif
                Describe(n->pDevice);
            }
        }

        void Close() {
            if (!DeviceReady) { return; }
            ma_device_uninit(&Device);
            DeviceReady = false;
        }
        bool OpenMode(bool exclusive) {
            ma_device_config c = ma_device_config_init(ma_device_type_playback);
            c.playback.format = ma_format_f32;
            c.playback.channels = 2;
            c.playback.shareMode = exclusive ? ma_share_mode_exclusive : ma_share_mode_shared;
            c.sampleRate = 0;                                   // 機器の本来のレート (変換が入らず遅れが小さい)
            c.performanceProfile = ma_performance_profile_low_latency;
            c.periodSizeInFrames = (ma_uint32)(std::max)(Options.BufferFrames, 0);
            c.periods = 2;
            c.dataCallback = &OnData;
            c.notificationCallback = &OnNotification;
            c.noFixedSizedCallback = MA_TRUE;                   // ミキサーはどの長さでも書けるので、長さをそろえる中間のバッファは使わない
#ifdef _WIN32
            const auto endpoint = DefaultEndpoint();
            if (!endpoint) { return false; }
            OpenedId = EndpointId(endpoint.Get());
            c.periodSizeInFrames = PeriodFrames(endpoint.Get(), exclusive);
            // 排他モードでは「周期 × 回数」がそのままバッファの長さになる。2 回にすると遅れが設定の 2 倍になる
            if (exclusive) { c.periods = 1; }
            c.wasapi.usage = ma_wasapi_usage_pro_audio;         // MMCSS の Pro Audio (音声のスレッドを優先する)
            c.wasapi.noAutoConvertSRC = MA_TRUE;
            c.wasapi.noDefaultQualitySRC = MA_TRUE;
            c.wasapi.noAutoStreamRouting = MA_TRUE;             // 付け替えは管理用スレッドが行う (miniaudio は排他モードの付け替えをしない)
#endif
            c.aaudio.usage = ma_aaudio_usage_game;
            c.aaudio.contentType = ma_aaudio_content_type_sonification;
            if (ma_device_init(&Context, &c, &Device) != MA_SUCCESS) { return false; }
            DeviceReady = true;
#ifdef __ANDROID__
            ShrinkBuffer(&Device);
#endif
            mixer::SetOutputRate((int)Device.sampleRate);
            LastRenderMs = NowMs();
            if (ma_device_start(&Device) != MA_SUCCESS) { Close(); return false; }
            Describe(&Device);
            return true;
        }
        bool Open() {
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
#ifdef __ANDROID__
            const bool exclusive = true;                        // ほかのアプリの音を止めないので、いつも先に試す
#else
            const bool exclusive = Options.Exclusive;
#endif
            return (exclusive && OpenMode(true)) || OpenMode(false);
        }
        bool NeedsReopen() {
            if (!DeviceReady || NowMs() - LastRenderMs.load(std::memory_order_relaxed) > StallMs) { return true; }
#ifdef _WIN32
            const std::wstring id = EndpointId(DefaultEndpoint().Get());
            if (!id.empty() && id != OpenedId) { return true; }
#endif
            return false;
        }
        void Run() {
#ifdef _WIN32
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
            std::unique_lock lock(WorkerLock);
            while (Running) {
                const bool stopped = Stopped;
                lock.unlock();
                if (stopped || NeedsReopen()) {
                    Close();
                    { std::lock_guard reset(WorkerLock); Stopped = false; }     // 閉じた時の知らせは数えない
                    if (!Open()) {
                        std::lock_guard description(DescriptionLock);
                        Description = "出力機器なし (接続を待っています)";
                    }
                }
                lock.lock();
                if (!Tried) { Tried = true; WorkerSignal.notify_all(); }
                // 開けていれば止まった知らせですぐ起きる。開けていない間は間隔をあけて試す
                WorkerSignal.wait_for(lock, WatchInterval, [] { return !Running || (Stopped && DeviceReady); });
            }
            lock.unlock();
            Close();
            if (ContextReady) { ma_context_uninit(&Context); ContextReady = false; }
#ifdef _WIN32
            if (SUCCEEDED(com)) { CoUninitialize(); }
#endif
        }
    }

    bool Init(const DeviceOptions& o) {
        std::unique_lock lock(WorkerLock);
        if (Running) { return true; }
        Options = o;
        if (Options.Rate <= 0) { Options.Rate = 48000; }
        mixer::SetOutputRate(Options.Rate);
        Running = true;
        Tried = Stopped = false;
        try { Worker = std::thread(Run); }
        catch (...) { Running = false; return false; }
        // 最初に開けたかどうかが分かるまで待つ (開けなくても、後で開けるまで試し続ける)
        WorkerSignal.wait_for(lock, std::chrono::seconds(5), [] { return Tried; });
        return true;
    }
    void Shutdown() {
        { std::lock_guard lock(WorkerLock); Running = false; }
        WorkerSignal.notify_all();
        if (Worker.joinable()) { Worker.join(); }
        DeleteAll();
    }
    bool IsInit() { std::lock_guard lock(WorkerLock); return Running; }
    int DeviceRate() { return mixer::OutputRate(); }
    const char* DeviceDescription() {
        static thread_local std::string copy;
        std::lock_guard lock(DescriptionLock);
        copy = Description;
        return copy.c_str();
    }
}
