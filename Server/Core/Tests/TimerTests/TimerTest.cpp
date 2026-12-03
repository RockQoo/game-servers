#include <gtest/gtest.h>

#include "Server/Core/Src/Timer/RepeatingTimer.h"
#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

namespace
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    using Core::RepeatingTimer;
    using Core::ThreadpoolTimer;

    // 조건이 참이 될 때까지 기다린다(상한 시간 안에). 고정 sleep 보다 빠르고 덜 흔들린다.
    template <typename F>
    bool WaitUntil(F&& condition, const std::chrono::milliseconds timeout = 2s)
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
        ASSERT_TRUE(WaitUntil([&] { return fired.load() == 1; }));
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
        timer.ArmAfter(10ms);  // 앞의 약속을 덮는다
        ASSERT_TRUE(WaitUntil([&] { return fired.load() == 1; }, 300ms));
    }

    // Cancel 은 돌고 있는 콜백이 끝날 때까지 기다린다: 돌아온 뒤에는 객체를 지워도 안전하다.
    TEST(ThreadpoolTimerTest, CancelWaitsForRunningCallback)
    {
        std::atomic<bool> inCallback{false};
        std::atomic<bool> callbackDone{false};
        ThreadpoolTimer timer([&] {
            inCallback = true;
            std::this_thread::sleep_for(80ms);
            callbackDone = true;
        });
        timer.ArmAfter(0ms);
        ASSERT_TRUE(WaitUntil([&] { return inCallback.load(); }));
        timer.Cancel();
        EXPECT_TRUE(callbackDone.load());
    }

    TEST(ThreadpoolTimerTest, CallbackExceptionIsContained)
    {
        std::atomic<int32_t> calls{0};
        ThreadpoolTimer timer([&] {
            calls.fetch_add(1);
            throw std::runtime_error("callback failed");
        });
        timer.ArmAfter(0ms);
        ASSERT_TRUE(WaitUntil([&] { return calls.load() == 1; }));
        timer.ArmAfter(0ms);  // 예외 뒤에도 다시 쓸 수 있다
        ASSERT_TRUE(WaitUntil([&] { return calls.load() == 2; }));
    }

    TEST(RepeatingTimerTest, FiresRepeatedlyAtInterval)
    {
        std::atomic<int32_t> ticks{0};
        RepeatingTimer timer;
        const auto start = Clock::now();
        timer.Start(20ms, [&] { ticks.fetch_add(1); });
        ASSERT_TRUE(WaitUntil([&] { return ticks.load() >= 10; }));
        const auto elapsed = Clock::now() - start;
        timer.Stop();

        // 10번에 최소 200ms. 다음 약속을 "이전 약속 + 주기"로 잡아 늦은 만큼 쌓이지 않는다(크게 넘지 않는다).
        EXPECT_GE(elapsed, 190ms);
        EXPECT_LT(elapsed, 1000ms);
    }

    TEST(RepeatingTimerTest, NoCallbackAfterStopReturns)
    {
        std::atomic<int32_t> ticks{0};
        RepeatingTimer timer;
        timer.Start(5ms, [&] { ticks.fetch_add(1); });
        ASSERT_TRUE(WaitUntil([&] { return ticks.load() >= 3; }));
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

    // 콜백 하나가 주기의 5배 넘게 걸리면 밀린 주기를 몰아서 돌리지 않고 건너뛴다(따라잡기 폭주 방지).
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
        ASSERT_TRUE(WaitUntil([&] { return timer.BypassCount() >= 1; }));
        timer.Stop();
        EXPECT_LT(ticks.load(), 10) << "밀린 12번을 한꺼번에 돌리면 안 된다";
    }
}
