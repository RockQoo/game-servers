#include <gtest/gtest.h>

#include "Server/Core/Src/Metrics/StripedCounters.h"
#include "Server/Core/Src/Network/TrafficStats.h"

namespace
{
    using namespace std::chrono_literals;

    // 전역 TrafficStats 를 켠 채로 끝나지 않게 되돌린다(같은 exe 의 다른 테스트가 기본값 꺼짐을 본다).
    struct TrafficEnabledGuard
    {
        explicit TrafficEnabledGuard(const bool enabled) noexcept { Core::TrafficStats::Instance().SetEnabled(enabled); }
        ~TrafficEnabledGuard() { Core::TrafficStats::Instance().SetEnabled(false); }

        TrafficEnabledGuard(const TrafficEnabledGuard&) = delete;
        TrafficEnabledGuard& operator=(const TrafficEnabledGuard&) = delete;
        TrafficEnabledGuard(TrafficEnabledGuard&&) = delete;
        TrafficEnabledGuard& operator=(TrafficEnabledGuard&&) = delete;
    };

    // 12-07 리뷰 C1-03 재현: 지표가 꺼져 있으면(기본) 송수신 계수기가 움직이지 않는다 -- 꺼진 상태에서 원자 더하기가 없다.
    // 수정 전에는 늘 세어 enqueued 1, sentBytes 100 이 됐다.
    TEST(TrafficStatsTest, DisabledByDefaultCountsNothing)
    {
        auto& stats = Core::TrafficStats::Instance();
        EXPECT_FALSE(stats.IsEnabled());
        const auto before = stats.Read();
        stats.OnEnqueued(100);
        stats.OnSent(100);
        stats.OnReceived(100, 3);
        const auto after = stats.Read();
        EXPECT_EQ(after.enqueued, before.enqueued);
        EXPECT_EQ(after.sentBytes, before.sentBytes);
        EXPECT_EQ(after.recvFrames, before.recvFrames);
    }

    // 켜면 여섯 값을 누적하고, Read 는 비우지 않는다(PerfReporter·Service::LogPerf 가 각자 앞 값을 들고 차이를 낸다).
    TEST(TrafficStatsTest, EnabledAccumulatesAndReadDoesNotReset)
    {
        const TrafficEnabledGuard guard{true};
        auto& stats = Core::TrafficStats::Instance();
        const auto before = stats.Read();
        stats.OnEnqueued(10);
        stats.OnEnqueued(20);
        stats.OnSent(25);
        stats.OnReceived(40, 3);
        const auto after = stats.Read();
        EXPECT_EQ(after.enqueued - before.enqueued, 2u);
        EXPECT_EQ(after.enqueuedBytes - before.enqueuedBytes, 30u);
        EXPECT_EQ(after.sends - before.sends, 1u);
        EXPECT_EQ(after.sentBytes - before.sentBytes, 25u);
        EXPECT_EQ(after.recvBytes - before.recvBytes, 40u);
        EXPECT_EQ(after.recvFrames - before.recvFrames, 3u);
        EXPECT_EQ(stats.Read().enqueued, after.enqueued) << "Read 는 비우지 않는다";
    }

    // 여러 스레드(레인·io 스레드 흉내)가 동시에 더해도 빠지는 값이 없다(칸 수보다 스레드가 많아 칸을 나눠 써도).
    TEST(TrafficStatsTest, ConcurrentAddsFromManyThreadsAreNotLost)
    {
        const TrafficEnabledGuard guard{true};
        auto& stats = Core::TrafficStats::Instance();
        const auto before = stats.Read();
        constexpr int kThreads = static_cast<int>(Core::StripeDetail::kStripes) + 8;
        constexpr int kPerThread = 2'000;
        std::vector<std::thread> threads;
        for (int index = 0; index < kThreads; ++index)
        {
            threads.emplace_back([&stats] {
                for (int count = 0; count < kPerThread; ++count)
                {
                    stats.OnEnqueued(3);
                    stats.OnReceived(5, 1);
                }
            });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }
        const auto after = stats.Read();
        constexpr auto kTotal = static_cast<uint64_t>(kThreads) * kPerThread;
        EXPECT_EQ(after.enqueued - before.enqueued, kTotal);
        EXPECT_EQ(after.enqueuedBytes - before.enqueuedBytes, kTotal * 3);
        EXPECT_EQ(after.recvFrames - before.recvFrames, kTotal);
        EXPECT_EQ(after.recvBytes - before.recvBytes, kTotal * 5);
    }

    // 칸 나눈 계수기: Take 는 비우고, 읽는 동안 다른 스레드가 더해도 Take 들의 합 = 더한 합.
    TEST(StripedCountersTest, TakeWhileAddingLosesNothing)
    {
        Core::StripedCounters<2> counters;
        counters.SetEnabled(true);
        std::atomic<bool> stop{false};
        constexpr int kThreads = 4;
        std::vector<std::thread> threads;
        std::atomic<uint64_t> added{0};
        for (int index = 0; index < kThreads; ++index)
        {
            threads.emplace_back([&] {
                uint64_t mine = 0;
                while (!stop.load(std::memory_order_relaxed))
                {
                    counters.Add(1);
                    ++mine;
                }
                added.fetch_add(mine);
            });
        }
        uint64_t taken = 0;
        const auto until = std::chrono::steady_clock::now() + 50ms;
        while (std::chrono::steady_clock::now() < until)
        {
            taken += counters.Take()[1];
        }
        stop = true;
        for (auto& thread : threads)
        {
            thread.join();
        }
        taken += counters.Take()[1];
        EXPECT_EQ(taken, added.load());
        EXPECT_EQ(counters.Take()[0], 0u);
    }

    // 12-07 2차 리뷰 C1-04 재현: 수명이 짧은 스레드(OS 스레드풀 타이머 콜백 등)가 칸 번호를 쓰고 끝나도, 오래 사는 스레드(레인·io)의 칸을
    // 살아 있는 다른 스레드가 받지 않는다. 수정 전에는 번호가 전역 증가값 % 64 라 짧은 스레드 64개가 지나가면 같은 칸이 다시 나왔다.
    TEST(StripedCountersTest, ShortLivedThreadsDoNotLandOnALiveThreadsStripe)
    {
        std::atomic<bool> stop{false};
        std::atomic<size_t> longStripe{Core::StripeDetail::kStripes};
        std::thread longLived([&] {
            longStripe = Core::StripeDetail::ThisThreadStripe();
            while (!stop.load())
            {
                std::this_thread::sleep_for(1ms);
            }
        });
        while (longStripe.load() == Core::StripeDetail::kStripes)
        {
            std::this_thread::sleep_for(1ms);
        }

        std::vector<size_t> shared;
        for (size_t index = 0; index < Core::StripeDetail::kStripes * 3; ++index)
        {
            size_t stripe = 0;
            std::thread([&stripe] { stripe = Core::StripeDetail::ThisThreadStripe(); }).join();
            if (stripe == longStripe.load())
            {
                shared.push_back(index);
            }
        }
        stop = true;
        longLived.join();
        EXPECT_TRUE(shared.empty()) << "짧은 스레드 " << shared.size() << "개가 살아 있는 스레드와 같은 칸(" << longStripe.load() << ")을 받았다";
    }

    // 꺼짐/켜짐 비용 비교(리뷰 C1-03·C1-04 숫자). 시간을 재므로 QA 에서는 돌리지 않는다:
    //   MetricsTests.exe --gtest_also_run_disabled_tests --gtest_filter=*CostBench*
    // 스레드 N 개가 같이 더할 때 한 번당 ns: 꺼짐(표시 읽기 + 분기), 칸 나눈 계수기 켜짐, 옛 방식(전역 원자 하나에 fetch_add).
    TEST(StripedCountersTest, DISABLED_CostBench)
    {
        constexpr int kPerThread = 5'000'000;
        const auto run = [](const int threadCount, const auto& add)
        {
            std::atomic<int> ready{0};
            std::atomic<bool> go{false};
            std::vector<std::thread> threads;
            for (int index = 0; index < threadCount; ++index)
            {
                threads.emplace_back([&] {
                    ready.fetch_add(1);
                    while (!go.load())
                    {
                        std::this_thread::yield();
                    }
                    for (int count = 0; count < kPerThread; ++count)
                    {
                        add();
                    }
                });
            }
            while (ready.load() != threadCount)
            {
                std::this_thread::yield();
            }
            const auto started = std::chrono::steady_clock::now();
            go = true;
            for (auto& thread : threads)
            {
                thread.join();
            }
            const auto ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - started).count();
            return ns / kPerThread;   // 스레드 하나가 한 번 더하는 데 든 평균(벽시계)
        };

        Core::StripedCounters<1> off;
        Core::StripedCounters<1> on;
        on.SetEnabled(true);
#pragma warning(push)
#pragma warning(disable : 4324)
        struct alignas(64) Shared
        {
            std::atomic<uint64_t> value{0};
        };
#pragma warning(pop)
        Shared shared;
        for (const int threadCount : {1, 4, 8, 16})
        {
            const double offNs = run(threadCount, [&] { off.Add(0); });
            const double onNs = run(threadCount, [&] { on.Add(0); });
            const double sharedNs = run(threadCount, [&] { shared.value.fetch_add(1, std::memory_order_relaxed); });
            std::printf("[CostBench] threads=%d off=%.2fns striped_on=%.2fns shared_atomic=%.2fns\n", threadCount, offNs, onNs, sharedNs);
        }
        EXPECT_GT(on.Read()[0], 0u);
    }
}
