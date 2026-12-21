#pragma once
// 演奏画面の時計。ふだんは steady_clock と同じ。
// リプレイを動画に書き出す間だけ、1 フレームずつ自分で進める時計に切り替える (実時間より速く・遅く描いても、動画の中の時間は正確に進む)。
// 描画・判定のスレッドからだけ使う。
#include <chrono>
#include <optional>

namespace gameclock {
    using Steady = std::chrono::steady_clock;
    using TimePoint = Steady::time_point;

    namespace detail {
        inline std::optional<TimePoint> Manual;
        inline Steady::duration Offset{};       // 手動で進めた後も時刻が飛ばない (戻らない) ようにするずれ
    }
    inline TimePoint Now() { return detail::Manual ? *detail::Manual : Steady::now() + detail::Offset; }
    inline bool IsManual() { return detail::Manual.has_value(); }
    // 手動にして at まで進める (戻すことはしない)
    inline void Set(TimePoint at) {
        const TimePoint now = Now();
        detail::Manual = at > now ? at : now;
    }
    // 実時間で進む時計に戻す
    inline void Release() {
        if (!detail::Manual) { return; }
        detail::Offset = *detail::Manual - Steady::now();
        detail::Manual.reset();
    }

    // 実時間で進んでいる時に、余分に進める (リプレイの早送り)
    inline void Skip(Steady::duration by) {
        if (detail::Manual) { *detail::Manual += by; }
        else { detail::Offset += by; }
    }

    // libarrier::Timer と同じ使い方で、上の時計を使うもの
    class Timer {
    public:
        void Start() {
            m_Start = m_Stopped ? m_Start + (Now() - m_StopAt) : Now();
            m_Running = true;
            m_Stopped = false;
        }
        void Reset() { *this = {}; }
        void Stop() {
            m_StopAt = Now();
            m_Running = false;
            m_Stopped = true;
        }
        bool IsRunning() const { return m_Running; }
        bool IsStopped() const { return m_Stopped; }
        struct Elapsed {
            Steady::duration Value{};
            double Second() const { return std::chrono::duration<double>(Value).count(); }
            double MilliSecond() const { return std::chrono::duration<double, std::milli>(Value).count(); }
        };
        Elapsed GetElapsed() const {
            if (!m_Running && !m_Stopped) { return {}; }
            return { (m_Stopped ? m_StopAt : Now()) - m_Start };
        }

    private:
        TimePoint m_Start{}, m_StopAt{};
        bool m_Running = false, m_Stopped = false;
    };
}
