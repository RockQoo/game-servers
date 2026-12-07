#pragma once

#include "Server/Core/Src/Metrics/StripedCounters.h"

namespace Core
{
    // 프로세스 전체가 주고받은 양(누적). 부하 측정 지표(Service::LogPerf, PerfReporter)가 주기마다 차이를 읽어 초당 값으로 쓴다.
    //
    // SendStats 는 "지금 쌓여 있는 양"(적체)이고 이것은 "흘러간 양"(처리량)이다. 둘을 나눠 두는 이유: 적체는 넣을 때
    // 더하고 나갈 때 빼는 값이라 처리량이 늘어도 그대로일 수 있다 -- 링크가 초당 몇 바이트를 실어 나르는지는 따로 세야 보인다.
    //
    // **기본 꺼짐**(12-07 리뷰 C1-03): 지표(intervals.perf_ms)를 켤 때만 센다. 꺼져 있으면 On* 은 켜짐 표시를 relaxed 로 한 번 읽고
    // 분기한다(AllocCounters 와 같은 꺼짐 방식, 원자 더하기 없음). 켜면 스레드마다 자기 칸에 더한다(StripedCounters) -- 세션마다 다른
    // io 스레드(송신·수신 완료)와 여러 레인(Enqueue)이 한 계수기를 다투지 않는다(리뷰 C1-04).
    // **전역인 이유**는 SendStats 와 같다(관측용 값 때문에 Session 생성 경로를 바꾸지 않는다).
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

        // 서버가 뜰 때 한 번(레인·io 스레드 전, Core::EnablePerfMetrics).
        void SetEnabled(const bool enabled) noexcept { _counters.SetEnabled(enabled); }
        [[nodiscard]] bool IsEnabled() const noexcept { return _counters.IsEnabled(); }

        // 송신 큐에 한 번 넣었다(Session::Enqueue -- 프레임 하나 또는 이미 이어 붙인 묶음 하나).
        void OnEnqueued(const size_t bytes) noexcept
        {
            if (!_counters.IsEnabled())
            {
                return;
            }
            _counters.Add(kEnqueued);
            _counters.Add(kEnqueuedBytes, bytes);
        }

        // WSASend 묶음 하나가 다 나갔다.
        void OnSent(const size_t bytes) noexcept
        {
            if (!_counters.IsEnabled())
            {
                return;
            }
            _counters.Add(kSends);
            _counters.Add(kSentBytes, bytes);
        }

        // 수신 완료 하나(bytes)와 거기서 잘라 낸 프레임 수.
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
            uint64_t enqueued{};       // 송신 큐에 넣은 횟수
            uint64_t enqueuedBytes{};  // 그 바이트
            uint64_t sends{};          // 다 나간 WSASend 묶음 수
            uint64_t sentBytes{};      // 그 바이트
            uint64_t recvBytes{};
            uint64_t recvFrames{};
        };

        // 누적값. 차이는 읽는 쪽이 앞 값을 들고 계산한다(읽기만 하므로 여러 곳에서 불러도 서로 구간을 빼앗지 않는다).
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

        enum : size_t
        {
            kEnqueued,
            kEnqueuedBytes,
            kSends,
            kSentBytes,
            kRecvBytes,
            kRecvFrames,
            kCount,
        };

        StripedCounters<kCount> _counters;
    };
}
