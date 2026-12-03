#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"

namespace Core
{
    // 블록에 들어갈 때 시각을 재고, 나갈 때 걸린 시간을 히스토그램에 넣는다.
    //
    //     { Core::ScopedTimer timer{histogram}; DoWork(); }
    //
    // 시계는 std::chrono::steady_clock(뒤로 가지 않는 시계)이다. 벽시계(system_clock)는 NTP 보정으로 뒤로 갈 수 있다.
    class ScopedTimer final
    {
    public:
        explicit ScopedTimer(LatencyHistogram& histogram) noexcept
            : _histogram(histogram)
            , _start(std::chrono::steady_clock::now())
        {
        }

        ~ScopedTimer() { _histogram.Record(std::chrono::steady_clock::now() - _start); }

        ScopedTimer(const ScopedTimer&) = delete;
        ScopedTimer& operator=(const ScopedTimer&) = delete;
        ScopedTimer(ScopedTimer&&) = delete;
        ScopedTimer& operator=(ScopedTimer&&) = delete;

    private:
        LatencyHistogram& _histogram;
        const std::chrono::steady_clock::time_point _start;
    };
}
