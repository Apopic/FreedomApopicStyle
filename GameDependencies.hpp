#pragma once
// Explicit dependencies of the Game interface; do not depend on a local Include.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Socket.h must precede the Windows API headers (Winsock include order).
#include "Library/Net.hpp"
#include "Library/RelayRoom.hpp"
#include "Library/RoomServer.hpp"
#include "Platform/Gfx.hpp"
#include "Platform/Text.hpp"
#include "Platform/Audio.hpp"
#include "Platform/Sys.hpp"
#include "Platform/Movie.hpp"
#ifndef __ANDROID__
#include <windows.h>
#include <windowsx.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <execution>

#endif
#include "libarrier/timer.hpp"
#include "magic_enum/magic_enum.hpp"
#include "Library/AddStruct.hpp"
#include "Library/Easing.hpp"
#include "Library/ExString.hpp"
#include "Library/ChartFile.hpp"
#include "Library/ExMath.hpp"
#include "Library/Input.hpp"
#include "Library/DiscordRpc.hpp"
#include "Library/TjaDocument.hpp"
#include "Library/SoundDevice.hpp"
#include "Library/ChartCatalog.hpp"
#include "Library/SkinCatalog.hpp"
#include "Library/EditorForms.hpp"
#include "Library/EditorAutosave.hpp"
#include "Library/SafeFile.hpp"
#include "Library/ChartCheck.hpp"
#include "Library/SongSort.hpp"
#include "Library/GameClock.hpp"
#include "Library/Replay.hpp"
#include "Library/ReplayIcon.hpp"
#include "Platform/Crash.hpp"
#include "Library/TempoEstimate.hpp"
#include "Library/AudioAlignment.hpp"
#include "Library/TimeStretch.hpp"
#include "Library/RecordingAudio.hpp"
#ifndef __ANDROID__
#include "Library/PlayRecorder.hpp"
#include "Library/ToolInstaller.hpp"
#else
#include <jni.h>
#include <android/native_activity.h>
// DxLib の頃の名前 (Android)。Platform の関数につなぐ
inline const ANativeActivity* GetNativeActivity() { return sys::NativeActivity(); }
struct TOUCHINPUTPOINT { int Device = 0; int ID = 0; int PositionX = 0; int PositionY = 0; };
constexpr int TOUCHINPUTPOINT_MAX = 16;
inline int GetTouchInputNum() { return sys::TouchCount(); }
// 前に呼んでから新しく触れた指 (DxLib の GetTouchInputDownLog)
inline int GetTouchInputDownLog(TOUCHINPUTPOINT* list, int max) {
    sys::TouchDown downs[TOUCHINPUTPOINT_MAX];
    const int n = sys::TakeTouchDowns(downs, std::min(max, TOUCHINPUTPOINT_MAX));
    for (int i = 0; i < n; ++i) { list[i] = { 0, (int)downs[i].Id, downs[i].X, downs[i].Y }; }
    return n;
}
inline int GetTouchInput(int index, int* x, int* y, int* id, int* device) {
    sys::Touch t;
    if (!sys::GetTouch(index, t)) { return -1; }
    if (x) { *x = t.X; } if (y) { *y = t.Y; } if (id) { *id = (int)t.Id; } if (device) { *device = 0; }
    return 0;
}
#include "Library/AndroidBridge.hpp"
#endif

namespace fs = std::filesystem;
