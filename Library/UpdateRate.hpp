#pragma once
#include <chrono>
#include <cstdint>

// Count completed intervals over wall time, including rendering and waiting.
// An instantaneous reciprocal average overweights fast ticks between frames.
struct UpdateRate {
    using Clock = std::chrono::steady_clock;
    Clock::time_point Start{};
    uint64_t Count = 0;
    double Rate = 0;
    bool Started = false;

    void Tick(Clock::time_point now = Clock::now()) {
        if (!Started) { Start = now; Started = true; return; }
        ++Count;
        const double elapsed = std::chrono::duration<double>(now - Start).count();
        if (elapsed >= 0.5) {
            Rate = Count / elapsed;
            Count = 0;
            Start = now;
        }
    }
};
