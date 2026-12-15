#pragma once

#include "Server/Core/Src/Metrics/StripedCounters.h"

namespace Core
{
    // 프로세스 전체가 주고받은 누적 양(처리량). SendStats(적체)와 나눈 이유: 적체는 처리량이 늘어도 그대로일 수 있다.
    // 기본 꺼짐: 꺼져 있으면 On* 은 relaxed 읽기 + 분기뿐(원자 더하기 없음). 켜면 StripedCounters 로
    // io 스레드·레인이 한 계수기를 다투지 않는다. 전역인 이유는 SendStats 와 같다.
    class TrafficStats final
    {
    public:
        [[nodiscard]] static TrafficStats& Instance()
        {
            static TrafficStats s_instance;
            return s_instance;
        }

        TrafficStats(const TrafficStats&) = delete;
        TrafficStats& operator=(const TrafficStats&) = delete;

        // 전제: 레인·io 스레드가 뜨기 전에 한 번(Core::EnablePerfMetrics).
        void SetEnabled(const bool isEnabled) noexcept { _counters.SetEnabled(isEnabled); }
        [[nodiscard]] bool IsEnabled() const noexcept { return _counters.IsEnabled(); }

        void OnEnqueued(const size_t bytes) noexcept
        {
            if (!_counters.IsEnabled())
            {
                return;
            }
            _counters.Add(kEnqueued);
            _counters.Add(kEnqueuedBytes, bytes);
        }

        void OnSent(const size_t bytes) noexcept
        {
            if (!_counters.IsEnabled())
            {
                return;
            }
            _counters.Add(kSends);
            _counters.Add(kSentBytes, bytes);
        }

        void OnReceived(const size_t bytes, const size_t frames) noexcept
        {
            if (!_counters.IsEnabled())
            {
                return;
            }
            _counters.Add(kRecvBytes, bytes);
            _counters.Add(kRecvFrames, frames);
        }

        struct Totals final
        {
            uint64_t enqueued{};
            uint64_t enqueuedBytes{};
            // 다 나간 WSASend 묶음 수
            uint64_t sends{};
            uint64_t sentBytes{};
            uint64_t recvBytes{};
            uint64_t recvFrames{};
        };

        // 누적값만 준다: 차이는 읽는 쪽이 계산해 여러 곳에서 불러도 서로 구간을 빼앗지 않는다.
        [[nodiscard]] Totals Read() const noexcept
        {
            const auto values = _counters.Read();
            return Totals{
                .enqueued = values[kEnqueued],
                .enqueuedBytes = values[kEnqueuedBytes],
                .sends = values[kSends],
                .sentBytes = values[kSentBytes],
                .recvBytes = values[kRecvBytes],
                .recvFrames = values[kRecvFrames],
            };
        }

    private:
        TrafficStats() = default;

        static constexpr size_t kEnqueued = 0;
        static constexpr size_t kEnqueuedBytes = 1;
        static constexpr size_t kSends = 2;
        static constexpr size_t kSentBytes = 3;
        static constexpr size_t kRecvBytes = 4;
        static constexpr size_t kRecvFrames = 5;
        static constexpr size_t kCount = 6;

        StripedCounters<kCount> _counters;
    };
}
