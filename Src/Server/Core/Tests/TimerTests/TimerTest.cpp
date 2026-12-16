#include <gtest/gtest.h>

#include "Server/Core/Src/Timer/RepeatingTimer.h"
#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

namespace
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    using Core::RepeatingTimer;
    using Core::ThreadpoolTimer;

    // 고정 sleep 대신 쓴다: 빠르고 덜 흔들린다.
    template <typename F>
    bool TryWaitUntil(F&& condition, const std::chrono::milliseconds timeout = 2s)
    {
        const auto deadline = Clock::now() + timeout;
        while (!condition())
        {
            if (Clock::now() > deadline)
            {
                return false;
            }
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    TEST(ThreadpoolTimerTest, FiresOnceAfterDelay)
    {
        std::atomic<int32_t> fired{0};
        Clock::time_point firedAt{};
        ThreadpoolTimer timer([&] {
            firedAt = Clock::now();
            fired.fetch_add(1);
        });

        const auto armedAt = Clock::now();
        timer.ArmAfter(30ms);
        ASSERT_TRUE(TryWaitUntil([&] { return fired.load() == 1; }));
        std::this_thread::sleep_for(60ms);

        EXPECT_EQ(fired.load(), 1) << "한 번 건 타이머는 한 번만 울린다";
        EXPECT_GE(firedAt - armedAt, 25ms) << "고해상도 타이머라 약속보다 크게 일찍 울리지 않는다";
    }

    TEST(ThreadpoolTimerTest, CancelBeforeExpiryPreventsCallback)
    {
        std::atomic<int32_t> fired{0};
        ThreadpoolTimer timer([&] { fired.fetch_add(1); });
        timer.ArmAfter(50ms);
        timer.Cancel();
        std::this_thread::sleep_for(100ms);
        EXPECT_EQ(fired.load(), 0);
    }

    TEST(ThreadpoolTimerTest, RearmReplacesPendingDeadline)
    {
        std::atomic<int32_t> fired{0};
        ThreadpoolTimer timer([&] { fired.fetch_add(1); });
        timer.ArmAfter(500ms);
        // 앞의 약속을 덮는다
        timer.ArmAfter(10ms);
        ASSERT_TRUE(TryWaitUntil([&] { return fired.load() == 1; }, 300ms));
    }

    // Cancel 은 돌고 있는 콜백이 끝날 때까지 기다린다: 돌아온 뒤에는 객체를 지워도 안전하다.
    TEST(ThreadpoolTimerTest, CancelWaitsForRunningCallback)
    {
        std::atomic<bool> isInCallback{false};
        std::atomic<bool> isCallbackDone{false};
        ThreadpoolTimer timer([&] {
            isInCallback = true;
            std::this_thread::sleep_for(80ms);
            isCallbackDone = true;
        });
        timer.ArmAfter(0ms);
        ASSERT_TRUE(TryWaitUntil([&] { return isInCallback.load(); }));
        timer.Cancel();
        EXPECT_TRUE(isCallbackDone.load());
    }

    TEST(ThreadpoolTimerTest, CallbackExceptionIsContained)
    {
        std::atomic<int32_t> calls{0};
        ThreadpoolTimer timer([&] {
            calls.fetch_add(1);
            throw std::runtime_error("callback failed");
        });
        timer.ArmAfter(0ms);
        ASSERT_TRUE(TryWaitUntil([&] { return calls.load() == 1; }));
        // 예외 뒤에도 다시 쓸 수 있다
        timer.ArmAfter(0ms);
        ASSERT_TRUE(TryWaitUntil([&] { return calls.load() == 2; }));
    }

    // 콜백이 던져도 다음 박자는 그대로 온다(BotServer 틱처럼 타이머 하나에 기대는 일이 조용히 멈추지 않게).
    TEST(RepeatingTimerTest, CallbackExceptionDoesNotStopTheTimer)
    {
        std::atomic<int32_t> calls{0};
        RepeatingTimer timer;
        timer.Start(10ms, [&] {
            if (calls.fetch_add(1) == 0)
            {
                throw std::runtime_error("첫 박자만 실패");
            }
        });
        EXPECT_TRUE(TryWaitUntil([&] { return calls.load() >= 3; }, 1s))
            << "첫 예외 뒤 박자가 이어지지 않았다. calls=" << calls.load();
        timer.Stop();
    }

    TEST(RepeatingTimerTest, FiresRepeatedlyAtInterval)
    {
        std::atomic<int32_t> ticks{0};
        RepeatingTimer timer;
        const auto start = Clock::now();
        timer.Start(20ms, [&] { ticks.fetch_add(1); });
        ASSERT_TRUE(TryWaitUntil([&] { return ticks.load() >= 10; }));
        const auto elapsed = Clock::now() - start;
        timer.Stop();

        // 다음 약속을 "이전 약속 + 주기"로 잡아 늦음이 쌓이지 않으므로 10번 = 약 200ms.
        EXPECT_GE(elapsed, 190ms);
        EXPECT_LT(elapsed, 1000ms);
    }

    TEST(RepeatingTimerTest, NoCallbackAfterStopReturns)
    {
        std::atomic<int32_t> ticks{0};
        RepeatingTimer timer;
        timer.Start(5ms, [&] { ticks.fetch_add(1); });
        ASSERT_TRUE(TryWaitUntil([&] { return ticks.load() >= 3; }));
        timer.Stop();
        const auto afterStop = ticks.load();
        std::this_thread::sleep_for(50ms);
        EXPECT_EQ(ticks.load(), afterStop);
    }

    TEST(RepeatingTimerTest, ZeroIntervalIsRejected)
    {
        std::atomic<int32_t> ticks{0};
        RepeatingTimer timer;
        timer.Start(0ms, [&] { ticks.fetch_add(1); });
        std::this_thread::sleep_for(30ms);
        EXPECT_EQ(ticks.load(), 0);
    }

    // 첫 콜백(120ms)이 주기의 5배(kBypassFactor)를 넘긴다.
    TEST(RepeatingTimerTest, LongCallbackCausesBypassInsteadOfBurst)
    {
        std::atomic<int32_t> ticks{0};
        RepeatingTimer timer;
        timer.Start(10ms, [&] {
            if (ticks.fetch_add(1) == 0)
            {
                std::this_thread::sleep_for(120ms);
            }
        });
        ASSERT_TRUE(TryWaitUntil([&] { return timer.BypassCount() >= 1; }));
        timer.Stop();
        EXPECT_LT(ticks.load(), 10) << "밀린 12번을 한꺼번에 돌리면 안 된다";
    }
}

namespace
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;

    // 첫 콜백 70ms 는 주기의 5배 안이라 건너뛰지 않고 다음 콜백이 늦게 돈다. 콜백 안의 지금 시각을 예정 시각으로 쓰면
    // 이 늦음이 0 으로 보인다 -- DueAt() 은 원래 박자 시각을 준다.
    TEST(RepeatingTimerLatenessTest, LateCallbackRunsAfterItsPlannedBeat)
    {
        constexpr auto kInterval = 20ms;
        std::mutex mutex;
        std::vector<Clock::time_point> firedTimes;
        std::vector<Clock::time_point> dueTimes;
        Core::RepeatingTimer timer;
        const auto startedAt = Clock::now();
        timer.Start(kInterval, [&] {
            size_t index = 0;
            {
                const std::lock_guard lock(mutex);
                firedTimes.push_back(Clock::now());
                dueTimes.push_back(timer.DueAt());
                index = firedTimes.size();
            }
            if (index == 1)
            {
                // 첫 콜백이 오래 걸린다
                std::this_thread::sleep_for(70ms);
            }
        });
        const auto deadline = Clock::now() + 2s;
        for (;;)
        {
            {
                const std::lock_guard lock(mutex);
                if (firedTimes.size() >= 3 || Clock::now() > deadline)
                {
                    break;
                }
            }
            std::this_thread::sleep_for(1ms);
        }
        timer.Stop();

        const std::lock_guard lock(mutex);
        ASSERT_GE(firedTimes.size(), 3u);
        const auto secondPlanned = startedAt + 2 * kInterval;
        EXPECT_GE(firedTimes[1] - secondPlanned, 40ms) << "둘째 콜백은 예정보다 약 50ms 늦다";
        EXPECT_GE(firedTimes[1] - firedTimes[0], 60ms) << "콜백 사이 간격이 설정 주기(20ms)와 다르다";
        EXPECT_LT(std::chrono::abs(dueTimes[1] - secondPlanned), 5ms) << "DueAt 은 원래 박자(시작 + 2 x 주기)다";
        EXPECT_GE(firedTimes[1] - dueTimes[1], 40ms) << "DueAt 부터 재면 늦음이 보인다";
    }
}
