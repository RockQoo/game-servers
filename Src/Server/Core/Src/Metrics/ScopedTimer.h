#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"

namespace Core
{
    // steady_clock 을 쓴다: system_clock 은 NTP 보정으로 뒤로 갈 수 있다.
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
