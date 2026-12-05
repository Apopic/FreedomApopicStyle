// 音声の出力 (Android: AAudio)。WASAPI 版 (Platform/Win/AudioDevice.cpp) と同じく、出力のスレッドから共有のミキサーを呼ぶ。
// 低遅延モード (AAUDIO_PERFORMANCE_MODE_LOW_LATENCY) で開き、使えれば排他 (ほかのアプリの音と混ぜない経路) にする。
// バッファは機器の 1 回分 (バースト) の 2 倍まで縮める。出力機器が変わったり抜かれたりしたら、同じ設定で開き直す。
#include "../Audio.hpp"
#include "../AudioMixer.hpp"
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snd {
    namespace {
        AAudioStream* Stream = nullptr;
        std::mutex StreamLock;
        std::string Description;
        DeviceOptions Options;
        aaudio_format_t Format = AAUDIO_FORMAT_PCM_FLOAT;
        int Channels = 2;
        std::vector<float> Scratch;         // 16bit で出す時の作業用 (出力のスレッドだけが使う)
        std::atomic_bool Reopening = false;

        aaudio_data_callback_result_t OnData(AAudioStream*, void*, void* audio, int32_t frames) {
            if (Format == AAUDIO_FORMAT_PCM_FLOAT && Channels == 2) {
                mixer::Render(static_cast<float*>(audio), frames);
                return AAUDIO_CALLBACK_RESULT_CONTINUE;
            }
            if (Scratch.size() < (size_t)frames * 2) { Scratch.resize((size_t)frames * 2); }
            mixer::Render(Scratch.data(), frames);
            if (Format == AAUDIO_FORMAT_PCM_FLOAT) {
                // モノラルなど: 左右を混ぜて詰める
                float* out = static_cast<float*>(audio);
                for (int32_t i = 0; i < frames; ++i) {
                    const float m = (Scratch[(size_t)i * 2] + Scratch[(size_t)i * 2 + 1]) * 0.5f;
                    for (int c = 0; c < Channels; ++c) { out[(size_t)i * Channels + c] = c < 2 ? Scratch[(size_t)i * 2 + c] : m; }
                }
            }
            else {
                int16_t* out = static_cast<int16_t*>(audio);
                for (int32_t i = 0; i < frames; ++i) {
                    for (int c = 0; c < Channels; ++c) {
                        const float v = c < 2 ? Scratch[(size_t)i * 2 + c] : (Scratch[(size_t)i * 2] + Scratch[(size_t)i * 2 + 1]) * 0.5f;
                        out[(size_t)i * Channels + c] = (int16_t)std::clamp(v * 32767.0f, -32768.0f, 32767.0f);
                    }
                }
            }
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }
        bool Open();
        void Close() {
            std::lock_guard lock(StreamLock);
            if (Stream) {
                AAudioStream_requestStop(Stream);
                AAudioStream_close(Stream);
                Stream = nullptr;
            }
        }
        // 出力機器が変わった・抜かれた: コールバックの中では開き直せないので別のスレッドで
        void OnError(AAudioStream*, void*, aaudio_result_t error) {
            if (error != AAUDIO_ERROR_DISCONNECTED || Reopening.exchange(true)) { return; }
            std::thread([] {
                Close();
                Open();
                Reopening = false;
            }).detach();
        }
        bool TryOpen(aaudio_sharing_mode_t sharing, aaudio_format_t format) {
            AAudioStreamBuilder* builder = nullptr;
            if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) { return false; }
            AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
            AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
            AAudioStreamBuilder_setSharingMode(builder, sharing);
            AAudioStreamBuilder_setFormat(builder, format);
            AAudioStreamBuilder_setChannelCount(builder, 2);
            AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
            AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_SONIFICATION);
            // サンプリングレートは指定しない (機器の本来のレートで開くと、変換が入らず遅れが小さい)
            AAudioStreamBuilder_setDataCallback(builder, &OnData, nullptr);
            AAudioStreamBuilder_setErrorCallback(builder, &OnError, nullptr);
            AAudioStream* stream = nullptr;
            const aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &stream);
            AAudioStreamBuilder_delete(builder);
            if (r != AAUDIO_OK || !stream) { return false; }
            Format = AAudioStream_getFormat(stream);
            Channels = std::max(1, (int)AAudioStream_getChannelCount(stream));
            const int rate = AAudioStream_getSampleRate(stream);
            mixer::SetOutputRate(rate > 0 ? rate : 48000);
            // バッファを縮める (バースト 2 回分。指定があればその大きさ以上)
            const int32_t burst = AAudioStream_getFramesPerBurst(stream);
            int32_t want = burst > 0 ? burst * 2 : 0;
            if (Options.BufferFrames > 0) { want = std::max(want, (int32_t)Options.BufferFrames); }
            if (want > 0) { AAudioStream_setBufferSizeInFrames(stream, want); }
            if (AAudioStream_requestStart(stream) != AAUDIO_OK) { AAudioStream_close(stream); return false; }
            const int32_t buffer = AAudioStream_getBufferSizeInFrames(stream);
            const bool exclusive = AAudioStream_getSharingMode(stream) == AAUDIO_SHARING_MODE_EXCLUSIVE;
            char text[128];
            std::snprintf(text, sizeof(text), "AAudio %s %dHz %.1fms", exclusive ? "排他" : "共有", rate, rate > 0 ? buffer * 1000.0 / rate : 0.0);
            Description = text;
            Stream = stream;
            return true;
        }
        bool Open() {
            std::lock_guard lock(StreamLock);
            if (Stream) { return true; }
            // 排他 (float) → 共有 (float) → 共有 (16bit) の順に試す
            return TryOpen(AAUDIO_SHARING_MODE_EXCLUSIVE, AAUDIO_FORMAT_PCM_FLOAT)
                || TryOpen(AAUDIO_SHARING_MODE_SHARED, AAUDIO_FORMAT_PCM_FLOAT)
                || TryOpen(AAUDIO_SHARING_MODE_SHARED, AAUDIO_FORMAT_PCM_I16);
        }
    }
    bool Init(const DeviceOptions& o) {
        if (Stream) { return true; }
        Options = o;
        return Open();
    }
    void Shutdown() {
        Close();
        DeleteAll();
    }
    bool IsInit() { return Stream != nullptr; }
    int DeviceRate() { return mixer::OutputRate(); }
    const char* DeviceDescription() { return Description.c_str(); }
}
