#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"
#include "Server/Core/Src/Pipeline/Message.h"

namespace Core
{
    // 레인 하나 = **스레드 1개 + 큐 1개 + mutex + condvar**.
    //
    // **스레드와 레인이 1:1**이라 `Basic#3`이 곧 3번 레인의 주인이고, 그 레인에 배정된
    // ownerId 의 일은 언제나 그 스레드 하나에서만 돈다 -- 어피니티가 그대로 성립한다.
    // 대가는 편중이다: 3번이 뜨겁고 5번이 놀아도 5번 스레드는 3번을 돕지 못한다. 대신 그 주인의
    // 상태를 락 없이 만질 수 있다 -- 이 프로젝트는 그쪽을 골랐다(README "핵심 설계").
    class LaneSet final
    {
    public:
        explicit LaneSet(const size_t laneCount)
            : _lanes(laneCount)
        {
        }

        ~LaneSet() { Stop(); }

        LaneSet(const LaneSet&) = delete;
        LaneSet& operator=(const LaneSet&) = delete;

        // 레인과 스레드를 만든다. 이름은 `Basic` 처럼 레인 이름이고, 스레드에는 `#N`이 붙는다.
        void Start(const std::string& name)
        {
            if (_running)
            {
                return;
            }
            _running = true;

            for (size_t index = 0; index < _lanes.size(); ++index)
            {
                _lanes[index].thread = std::thread([this, name, index]
                {
                    SetThreadName(name + "#" + std::to_string(index));
                    Run(_lanes[index]);
                });
            }
        }

        // **밀린 것을 전부 소진한 뒤** 스레드를 끝낸다. 급하게 내리면 몇 초 분량의 플레이
        // 결과가 사라진다.
        void Stop()
        {
            if (!_running)
            {
                return;
            }
            _running = false;

            // **깨우고 나서 join 한다.** 소비자는 stopping 을 보고, 자기 큐뿐 아니라 **프로세스의 모든 레인이
            // 빌 때까지**(InFlight() == 0) 남는다. 자기 큐만 보고 나가면, 아직 도는 다른 레인이 이 레인으로
            // 넘긴 메시지(예: BASIC -> DB, LB -> BASIC)가 소비자 없는 큐에 남아 사라진다. 상대가 끝없이 일을
            // 만들어 내면 영영 못 나가므로 상한 시간(kDrainTimeout)을 둔다.
            _stopDeadline = std::chrono::steady_clock::now() + kDrainTimeout;
            for (auto& lane : _lanes)
            {
                {
                    const std::lock_guard<std::mutex> guard(lane.mutex);
                    lane.stopping = true;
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

        // laneIndex 번 레인에 넣는다. 어느 스레드에서 불러도 된다.
        void Post(const size_t laneIndex, MessagePtr message)
        {
            auto& lane = _lanes[laneIndex];
            InFlight().fetch_add(1, std::memory_order_acq_rel);
            {
                const std::lock_guard<std::mutex> guard(lane.mutex);
                message->enqueuedAt = std::chrono::steady_clock::now();
                lane.queue.push_back(std::move(message));
                lane.pending.store(lane.queue.size(), std::memory_order_relaxed);
            }
            lane.ready.notify_one();
        }

        [[nodiscard]] size_t LaneCount() const noexcept { return _lanes.size(); }

        // 그 레인에 아직 처리되지 않고 남은 개수. **이 값이 계속 크면 그 레인이 밀린 것**이라
        // 부하에서 제일 먼저 볼 수다.
        [[nodiscard]] size_t PendingCount(const size_t laneIndex) const noexcept
        {
            return _lanes[laneIndex].pending.load(std::memory_order_relaxed);
        }

        // 이 레인 묶음의 지연 분포(모든 레인 합). 큐 대기 = Post 부터 꺼낼 때까지, 처리 = 핸들러 한 번.
        // 읽은 구간을 비운다 -- 통계 타이머 한 곳에서만 부른다.
        [[nodiscard]] HistogramSnapshot TakeQueueWait() noexcept { return _queueWait.SnapshotAndReset(); }
        [[nodiscard]] HistogramSnapshot TakeHandle() noexcept { return _handle.SnapshotAndReset(); }

        // 레인 하나의 부하 지표(지난번 부른 뒤로의 양). 쓰는 것은 그 레인 스레드 하나, 읽는 것은 지표 스레드 하나다.
        // **지표를 켰을 때만 센다**(SetActivityEnabled, 12-07 리뷰 C1-03) -- 꺼져 있으면 레인은 계수기를 만지지 않는다.
        //   busyNs      핸들러 안에 있던 시간 합. 구간 길이로 나누면 그 스레드의 바쁜 비율 -- 묶음 합(TakeHandle().sum)으로는
        //               "8개 중 한 레인만 100%"가 평균 12.5%로 묻힌다
        //   wakes       잠들었다 깨어난 횟수(큐가 비어 기다리다가 notify 로 일어남)
        //   emptyWakes  깨어났는데 일이 없어 그대로 다시 잠든 횟수(가짜 깨어남)
        //   singleWakes 깨어나 메시지 하나만 처리하고 다시 잠든 횟수 -- 메시지마다 문맥 전환이 한 번씩 드는 모양
        struct LaneActivity final
        {
            int64_t busyNs{};
            uint64_t wakes{};
            uint64_t emptyWakes{};
            uint64_t singleWakes{};
        };
        [[nodiscard]] LaneActivity TakeActivity(const size_t laneIndex) noexcept
        {
            // 레인은 누적값만 쓰고(단일 작성자라 원자 RMW 없이 store), 차이는 읽는 쪽이 앞 값을 들고 낸다 -- 읽는 쪽이 비우면(exchange)
            // 작성자의 load 와 store 사이에 끼어 그 구간 몫이 사라진다.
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

        // 레인 지표(TakeActivity)를 셀지. 프로세스에 하나이고 서버가 뜰 때 한 번 정한다(Core::EnablePerfMetrics, 레인 시작 전 --
        // 레인은 시작할 때 한 번 읽는다).
        static void SetActivityEnabled(const bool enabled) noexcept { ActivityEnabled().store(enabled, std::memory_order_relaxed); }

    private:
        // C4324(맞춤 때문에 채움)는 의도한 결과다 -- 아래 Activity 를 캐시 라인에 맞춘다(MessageProducer::LaneCounter 주석).
#pragma warning(push)
#pragma warning(disable : 4324)
        struct Lane
        {
            std::mutex mutex;
            std::condition_variable ready;
            std::deque<MessagePtr> queue;
            std::thread thread;
            bool stopping{false};

            // 큐 길이를 락 없이 읽으려고 따로 둔다 -- 통계를 보려고 소비자를 멈춰 세울 수는 없다.
            std::atomic<size_t> pending{0};

            // 부하 지표(TakeActivity). 쓰는 것은 이 레인 스레드 하나라 RMW 없이 relaxed load + store 로 더한다(Bump).
            // **캐시 라인을 따로 둔다** -- 위 mutex·pending 은 생산자(다른 레인·io 스레드)가 Post 마다 쓰는 줄이라, 같은 줄에 두면
            // 레인이 계수기를 쓸 때마다 생산자의 줄을 뺏는다(12-07 리뷰 C1-03).
            struct alignas(64) Activity
            {
                std::atomic<int64_t> busyNs{0};
                std::atomic<uint64_t> wakes{0};
                std::atomic<uint64_t> emptyWakes{0};
                std::atomic<uint64_t> singleWakes{0};
            };
            Activity activity;

            // 지표 스레드가 앞에 읽은 누적값(TakeActivity 만 쓴다).
            LaneActivity lastTaken{};
        };
#pragma warning(pop)

        // 단일 작성자 계수기 더하기(RMW 없이). 읽는 쪽은 load 만 하므로 찢긴 값을 보지 않는다.
        template <typename T>
        static void Bump(std::atomic<T>& counter, const T amount) noexcept
        {
            counter.store(counter.load(std::memory_order_relaxed) + amount, std::memory_order_relaxed);
        }

        [[nodiscard]] static std::atomic<bool>& ActivityEnabled() noexcept
        {
            static std::atomic<bool> s_enabled{false};
            return s_enabled;
        }

        // 프로세스의 모든 레인에 들어 있거나 처리 중인 메시지 수. 레인 묶음(프로듀서)이 여럿이고
        // 서로 메시지를 넘기므로 묶음마다가 아니라 프로세스에 하나다.
        [[nodiscard]] static std::atomic<int64_t>& InFlight() noexcept
        {
            static std::atomic<int64_t> s_inFlight{0};
            return s_inFlight;
        }

        static constexpr auto kDrainTimeout = std::chrono::seconds(3);

        void Run(Lane& lane)
        {
            // 지난번 깨어난 뒤 처리한 메시지 수(부하 지표 singleWakes). 처음 잠들기 전은 깨어난 것이 아니라 -1 로 둔다.
            int64_t handledSinceWake = -1;
            // 켜짐 표시는 레인이 시작할 때 한 번 읽는다(서버는 레인 시작 전에 정한다) -- 메시지마다 다시 읽지 않는다.
            const bool counted = ActivityEnabled().load(std::memory_order_relaxed);
            for (;;)
            {
                MessagePtr message;
                {
                    std::unique_lock<std::mutex> guard(lane.mutex);
                    if (!lane.stopping && lane.queue.empty())
                    {
                        if (counted && handledSinceWake == 1)
                        {
                            Bump(lane.activity.singleWakes, uint64_t{1});
                        }
                        // wait(조건) 을 풀어 쓴 것이다 -- 깨어난 횟수와 일 없이 깨어난 횟수를 세려고.
                        while (lane.queue.empty() && !lane.stopping)
                        {
                            lane.ready.wait(guard);
                            if (counted)
                            {
                                Bump(lane.activity.wakes, uint64_t{1});
                                if (lane.queue.empty() && !lane.stopping)
                                {
                                    Bump(lane.activity.emptyWakes, uint64_t{1});
                                }
                            }
                        }
                        handledSinceWake = 0;
                    }

                    if (lane.queue.empty())
                    {
                        // 멈추는 중이다. **프로세스 전체가 빌 때까지** 짧게 기다리며 남는다 -- 다른 레인이
                        // 아직 이 레인으로 넘길 수 있다. 다 비었거나 상한 시간이 지나면 나간다.
                        if (InFlight().load(std::memory_order_acquire) == 0 ||
                            std::chrono::steady_clock::now() >= _stopDeadline)
                        {
                            return;
                        }
                        lane.ready.wait_for(guard, std::chrono::milliseconds(5));
                        continue;
                    }

                    message = std::move(lane.queue.front());
                    lane.queue.pop_front();
                    lane.pending.store(lane.queue.size(), std::memory_order_relaxed);
                }

                // 큐에서 기다린 시간과 핸들러가 걸린 시간을 따로 잰다. 둘을 나눠야 "레인이 밀렸다"가 "일이 몰렸다"
                // (대기↑ 처리 그대로)인지 "일 하나가 느려졌다"(처리↑)인지 갈린다. 시계는 메시지당 두 번 읽는다.
                const auto dequeuedAt = std::chrono::steady_clock::now();
                _queueWait.Record(dequeuedAt - message->enqueuedAt);
                message->targetProcessor->OnMessage(*message);
                const auto handled = std::chrono::steady_clock::now() - dequeuedAt;
                _handle.Record(handled);
                if (counted)
                {
                    Bump(lane.activity.busyNs, static_cast<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(handled).count()));
                }
                if (handledSinceWake >= 0)
                {
                    ++handledSinceWake;
                }
                InFlight().fetch_sub(1, std::memory_order_acq_rel);
            }
        }

        std::chrono::steady_clock::time_point _stopDeadline{};

        static void SetThreadName(const std::string& name);

        // Lane 은 mutex/condvar 때문에 이동도 복사도 안 된다. deque 는 원소를 제자리에
        // 만들고 재할당하지 않으므로 그대로 쓸 수 있다(vector 는 안 된다).
        std::deque<Lane> _lanes;
        bool _running{false};

        LatencyHistogram _queueWait;
        LatencyHistogram _handle;
    };
}
