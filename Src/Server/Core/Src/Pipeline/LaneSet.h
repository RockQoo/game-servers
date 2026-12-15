#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"
#include "Server/Core/Src/Pipeline/Message.h"
#include "Server/Core/Src/Thread/ThreadName.h"

namespace Core
{
    // 스레드와 레인이 1:1: 그 레인 ownerId 의 일은 언제나 그 스레드 하나에서만 돌아 주인 상태를 락 없이 만진다.
    // 대가는 편중(노는 레인이 뜨거운 레인을 돕지 못한다). 자세히: README "핵심 기술" 1·2
    class LaneSet final
    {
    public:
        using UPtr = std::unique_ptr<LaneSet>;

        explicit LaneSet(const size_t laneCount)
            : _lanes(laneCount)
        {
        }

        ~LaneSet() { Stop(); }

        LaneSet(const LaneSet&) = delete;
        LaneSet& operator=(const LaneSet&) = delete;

        void Start(const std::string& name)
        {
            if (_isRunning)
            {
                return;
            }
            _isRunning = true;

            for (size_t index = 0; index < _lanes.size(); ++index)
            {
                _lanes[index].thread = std::thread([this, name, index]
                {
                    SetCurrentThreadName(name + "#" + std::to_string(index));
                    Run(_lanes[index]);
                });
            }
        }

        // 밀린 것을 전부 소진한 뒤 끝낸다(급하게 내리면 몇 초 분량의 플레이 결과가 사라진다).
        void Stop()
        {
            if (!_isRunning)
            {
                return;
            }
            _isRunning = false;

            // 소비자는 자기 큐가 아니라 프로세스의 모든 레인이 빌 때까지(InFlight() == 0) 남는다: 자기 큐만 보면 다른 레인이
            // 넘긴 메시지(BASIC -> DB 등)가 소비자 없는 큐에 남아 사라진다. 일이 끝없이 생기면 못 나가므로 kDrainTimeout.
            _stopDeadline = std::chrono::steady_clock::now() + kDrainTimeout;
            for (auto& lane : _lanes)
            {
                {
                    const std::lock_guard<std::mutex> guard(lane.mutex);
                    lane.isStopping = true;
                }
                lane.ready.notify_all();
            }

            for (auto& lane : _lanes)
            {
                if (lane.thread.joinable())
                {
                    lane.thread.join();
                }
            }
        }

        // 어느 스레드에서 불러도 된다.
        void Post(const size_t laneIndex, Message::UPtr message)
        {
            auto& lane = _lanes[laneIndex];
            InFlight().fetch_add(1, std::memory_order_acq_rel);
            {
                const std::lock_guard<std::mutex> guard(lane.mutex);
                message->enqueuedAt = std::chrono::steady_clock::now();
                lane.messages.push_back(std::move(message));
                lane.pending.store(lane.messages.size(), std::memory_order_relaxed);
            }
            lane.ready.notify_one();
        }

        [[nodiscard]] size_t LaneCount() const noexcept { return _lanes.size(); }

        [[nodiscard]] size_t PendingCount(const size_t laneIndex) const noexcept
        {
            return _lanes[laneIndex].pending.load(std::memory_order_relaxed);
        }

        // 읽은 구간을 비운다 -- 통계 타이머 한 곳에서만 부른다.
        [[nodiscard]] HistogramSnapshot TakeQueueWait() noexcept { return _queueWait.SnapshotAndReset(); }
        [[nodiscard]] HistogramSnapshot TakeHandle() noexcept { return _handle.SnapshotAndReset(); }

        // 쓰는 것은 그 레인 스레드 하나, 읽는 것은 지표 스레드 하나. 지표를 켰을 때만 센다(SetActivityEnabled).
        // busyNs 를 레인마다 두는 이유: 묶음 합으로는 "8개 중 한 레인만 100%"가 평균 12.5%로 묻힌다.
        struct LaneActivity final
        {
            int64_t busyNs{};
            uint64_t wakes{};
            uint64_t emptyWakes{};
            uint64_t singleWakes{};
        };
        [[nodiscard]] LaneActivity TakeActivity(const size_t laneIndex) noexcept
        {
            // 레인은 누적값만 쓰고 차이는 읽는 쪽이 앞 값으로 낸다: 읽는 쪽이 비우면(exchange) 작성자의 load 와 store
            // 사이에 끼어 그 구간 몫이 사라진다.
            auto& lane = _lanes[laneIndex];
            const LaneActivity now{
                .busyNs = lane.activity.busyNs.load(std::memory_order_relaxed),
                .wakes = lane.activity.wakes.load(std::memory_order_relaxed),
                .emptyWakes = lane.activity.emptyWakes.load(std::memory_order_relaxed),
                .singleWakes = lane.activity.singleWakes.load(std::memory_order_relaxed),
            };
            const auto last = std::exchange(lane.lastTaken, now);
            return LaneActivity{
                .busyNs = now.busyNs - last.busyNs,
                .wakes = now.wakes - last.wakes,
                .emptyWakes = now.emptyWakes - last.emptyWakes,
                .singleWakes = now.singleWakes - last.singleWakes,
            };
        }

        // 전제: 레인 시작 전에 한 번 정한다(Core::EnablePerfMetrics) -- 레인은 시작할 때 한 번만 읽는다.
        static void SetActivityEnabled(const bool isEnabled) noexcept
        {
            ActivityEnabled().store(isEnabled, std::memory_order_relaxed);
        }

    private:
        // C4324(맞춤 때문에 채움)는 의도한 것 -- Activity 를 캐시 라인에 맞춘다.
#pragma warning(push)
#pragma warning(disable : 4324)
        struct Lane
        {
            std::mutex mutex;
            std::condition_variable ready;
            std::deque<Message::UPtr> messages;
            std::thread thread;
            bool isStopping{false};

            // 통계를 보려고 소비자를 멈춰 세울 수 없어 큐 길이를 락 없이 따로 둔다.
            std::atomic<size_t> pending{0};

            // 캐시 라인을 따로 둔다: mutex·pending 은 생산자가 Post 마다 쓰는 줄이라 같은 줄이면 레인이 계수기를 쓸 때마다
            // 생산자의 줄을 뺏는다.
            struct alignas(std::hardware_destructive_interference_size) Activity
            {
                std::atomic<int64_t> busyNs{0};
                std::atomic<uint64_t> wakes{0};
                std::atomic<uint64_t> emptyWakes{0};
                std::atomic<uint64_t> singleWakes{0};
            };
            Activity activity;

            // TakeActivity(지표 스레드)만 쓴다.
            LaneActivity lastTaken{};
        };
#pragma warning(pop)

        // 전제: 단일 작성자(RMW 없이 더한다).
        template <typename T>
        static void Bump(std::atomic<T>& counter, const T amount) noexcept
        {
            counter.store(counter.load(std::memory_order_relaxed) + amount, std::memory_order_relaxed);
        }

        [[nodiscard]] static std::atomic<bool>& ActivityEnabled() noexcept
        {
            static std::atomic<bool> s_isEnabled{false};
            return s_isEnabled;
        }

        // 프로듀서끼리 메시지를 넘기므로 묶음마다가 아니라 프로세스에 하나다.
        [[nodiscard]] static std::atomic<int64_t>& InFlight() noexcept
        {
            static std::atomic<int64_t> s_inFlight{0};
            return s_inFlight;
        }

        static constexpr auto kDrainTimeout = std::chrono::seconds(3);
        // 멈추는 중 빈 레인이 다른 레인의 넘김·마감 시각을 다시 보는 간격
        static constexpr auto kStopPollInterval = std::chrono::milliseconds(5);

        void Run(Lane& lane)
        {
            // 처음 잠들기 전은 깨어난 것이 아니라 -1.
            int64_t handledSinceWake = -1;
            const bool isCounted = ActivityEnabled().load(std::memory_order_relaxed);
            for (;;)
            {
                Message::UPtr message;
                {
                    std::unique_lock<std::mutex> guard(lane.mutex);
                    if (!lane.isStopping && lane.messages.empty())
                    {
                        if (isCounted && handledSinceWake == 1)
                        {
                            Bump(lane.activity.singleWakes, uint64_t{1});
                        }
                        // wait(조건) 을 풀어 쓴 것: 깨어난 횟수와 일 없이 깨어난 횟수를 세려고.
                        while (lane.messages.empty() && !lane.isStopping)
                        {
                            lane.ready.wait(guard);
                            if (isCounted)
                            {
                                Bump(lane.activity.wakes, uint64_t{1});
                                if (lane.messages.empty() && !lane.isStopping)
                                {
                                    Bump(lane.activity.emptyWakes, uint64_t{1});
                                }
                            }
                        }
                        handledSinceWake = 0;
                    }

                    if (lane.messages.empty())
                    {
                        // 멈추는 중: 다른 레인이 아직 이 레인으로 넘길 수 있어 프로세스 전체가 빌 때까지 남는다.
                        if (InFlight().load(std::memory_order_acquire) == 0 ||
                            std::chrono::steady_clock::now() >= _stopDeadline)
                        {
                            return;
                        }
                        lane.ready.wait_for(guard, kStopPollInterval);
                        continue;
                    }

                    message = std::move(lane.messages.front());
                    lane.messages.pop_front();
                    lane.pending.store(lane.messages.size(), std::memory_order_relaxed);
                }

                // 대기와 처리를 따로 잰다: 일이 몰렸는지(대기↑) 일 하나가 느려졌는지(처리↑) 가르려고.
                const auto dequeuedAt = std::chrono::steady_clock::now();
                _queueWait.Record(dequeuedAt - message->enqueuedAt);
                message->targetProcessor->OnMessage(*message);
                const auto handled = std::chrono::steady_clock::now() - dequeuedAt;
                _handle.Record(handled);
                if (isCounted)
                {
                    Bump(lane.activity.busyNs,
                         static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(handled).count()));
                }
                if (handledSinceWake >= 0)
                {
                    ++handledSinceWake;
                }
                InFlight().fetch_sub(1, std::memory_order_acq_rel);
            }
        }

        std::chrono::steady_clock::time_point _stopDeadline{};

        // vector 로 바꾸면 안 된다: Lane 은 mutex/condvar 때문에 이동이 안 되고, deque 는 재할당하지 않는다.
        std::deque<Lane> _lanes;
        bool _isRunning{false};

        LatencyHistogram _queueWait;
        LatencyHistogram _handle;
    };
}
