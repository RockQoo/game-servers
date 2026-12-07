#pragma once

namespace Core
{
    // 프로세스 전체가 주고받은 양(누적). 부하 측정 지표(Service::LogPerf)가 주기마다 차이를 읽어 초당 값으로 쓴다.
    //
    // SendStats 는 "지금 쌓여 있는 양"(적체)이고 이것은 "흘러간 양"(처리량)이다. 둘을 나눠 두는 이유: 적체는 넣을 때
    // 더하고 나갈 때 빼는 값이라 처리량이 늘어도 그대로일 수 있다 -- 링크가 초당 몇 바이트를 실어 나르는지는 따로 세야 보인다.
    //
    // **스레드 규약**: 세션마다 다른 io 스레드(송신 완료·수신 완료)와 여러 레인(Enqueue)이 동시에 더하므로 RMW(fetch_add)다.
    // 계수기마다 캐시 라인을 따로 둔다 -- 붙여 두면 송신 완료와 수신 완료가 서로의 줄을 뺏는다(MessageProducer::LaneCounter 와 같은 이유).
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

        // 송신 큐에 한 번 넣었다(Session::Enqueue -- 프레임 하나 또는 이미 이어 붙인 묶음 하나).
        void OnEnqueued(const size_t bytes) noexcept
        {
            _enqueued.value.fetch_add(1, std::memory_order_relaxed);
            _enqueuedBytes.value.fetch_add(bytes, std::memory_order_relaxed);
        }

        // WSASend 묶음 하나가 다 나갔다.
        void OnSent(const size_t bytes) noexcept
        {
            _sends.value.fetch_add(1, std::memory_order_relaxed);
            _sentBytes.value.fetch_add(bytes, std::memory_order_relaxed);
        }

        // 수신 완료 하나(bytes)와 거기서 잘라 낸 프레임 수.
        void OnReceived(const size_t bytes, const size_t frames) noexcept
        {
            _recvBytes.value.fetch_add(bytes, std::memory_order_relaxed);
            _recvFrames.value.fetch_add(frames, std::memory_order_relaxed);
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
            return Totals{
                .enqueued = _enqueued.value.load(std::memory_order_relaxed),
                .enqueuedBytes = _enqueuedBytes.value.load(std::memory_order_relaxed),
                .sends = _sends.value.load(std::memory_order_relaxed),
                .sentBytes = _sentBytes.value.load(std::memory_order_relaxed),
                .recvBytes = _recvBytes.value.load(std::memory_order_relaxed),
                .recvFrames = _recvFrames.value.load(std::memory_order_relaxed),
            };
        }

    private:
        TrafficStats() = default;

        // C4324(맞춤 때문에 채움)는 의도한 결과다 -- MessageProducer::LaneCounter 주석.
#pragma warning(push)
#pragma warning(disable : 4324)
        struct alignas(64) Counter
        {
            std::atomic<uint64_t> value{0};
        };
#pragma warning(pop)

        Counter _enqueued;
        Counter _enqueuedBytes;
        Counter _sends;
        Counter _sentBytes;
        Counter _recvBytes;
        Counter _recvFrames;
    };
}
