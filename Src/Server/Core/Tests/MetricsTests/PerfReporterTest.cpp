#include <gtest/gtest.h>

#include "Server/Core/Src/Metrics/PerfReporter.h"

// 지표 스레드(PerfReporter::Start, 12-07 리뷰 C1-06·C1-12): 자기 이름("Perf")이 붙은 스레드에서 돌고, 콜백에 앞 회차 뒤로 실제 흐른
// 시간을 넘긴다(앞 회차가 오래 걸리면 다음 간격은 설정 주기보다 길다).
namespace
{
    using namespace std::chrono_literals;

    TEST(PerfReporterTest, RunsOnANamedThreadAndPassesTheRealElapsedTime)
    {
        std::mutex mutex;
        std::vector<std::chrono::nanoseconds> elapsed;
        std::atomic<uint32_t> perfThreadId{0};
        Core::PerfReporter reporter;
        reporter.Start(100ms, [&](const std::chrono::nanoseconds sinceLast) {
            size_t count = 0;
            {
                const std::lock_guard lock(mutex);
                elapsed.push_back(sinceLast);
                count = elapsed.size();
            }
            perfThreadId = ::GetCurrentThreadId();
            if (count == 1)
            {
                std::this_thread::sleep_for(250ms);   // 첫 회차가 오래 걸린다
            }
        });

        const auto deadline = std::chrono::steady_clock::now() + 5s;
        for (;;)
        {
            {
                const std::lock_guard lock(mutex);
                if (elapsed.size() >= 3 || std::chrono::steady_clock::now() > deadline)
                {
                    break;
                }
            }
            std::this_thread::sleep_for(5ms);
        }
        Core::ProcessSampler sampler;
        const auto sample = sampler.Sample();   // 지표 스레드가 살아 있을 때
        reporter.Stop();

        const std::lock_guard lock(mutex);
        ASSERT_GE(elapsed.size(), 3u);
        EXPECT_GE(elapsed[0], 90ms);
        EXPECT_LT(elapsed[0], 200ms);
        EXPECT_GE(elapsed[1], 240ms) << "앞 회차가 250ms 걸렸으면 다음 간격은 설정 주기(100ms)가 아니라 그만큼이다";

        const auto found = std::ranges::find(sample.threads, perfThreadId.load(), &Core::ThreadSample::threadId);
        ASSERT_NE(found, sample.threads.end());
        EXPECT_EQ(found->name, "Perf");
    }

    TEST(PerfReporterTest, StopReturnsPromptlyAndTwiceIsFine)
    {
        Core::PerfReporter reporter;
        std::atomic<int> calls{0};
        reporter.Start(60'000ms, [&](std::chrono::nanoseconds) { ++calls; });
        const auto started = std::chrono::steady_clock::now();
        reporter.Stop();
        reporter.Stop();
        EXPECT_LT(std::chrono::steady_clock::now() - started, 1s) << "긴 주기를 기다리지 않고 바로 끝난다";
        EXPECT_EQ(calls.load(), 0);
    }
}
