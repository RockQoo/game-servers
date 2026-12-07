#include <gtest/gtest.h>

#include "Server/Core/Src/Metrics/ProcessSampler.h"

namespace
{
    using namespace std::chrono_literals;
    using Core::ProcessSample;
    using Core::ProcessSampler;
    using Core::ThreadSample;

    // 1초 = 1e7 (100ns 단위).
    constexpr int64_t kSecond100ns = 10'000'000;

    TEST(ProcessSamplerTest, DiffComputesCpuPercentPerCoreAndContextSwitches)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{
            .at = start,
            .processCpu100ns = 0,
            .privateBytes = 1000,
            .threads = {ThreadSample{.threadId = 1, .name = "Tick#0", .cpu100ns = 0, .contextSwitches = 10},
                        ThreadSample{.threadId = 2, .name = "", .cpu100ns = 0, .contextSwitches = 5}},
        };
        const ProcessSample now{
            .at = start + 2s,
            .processCpu100ns = 3 * kSecond100ns,   // 2초 동안 CPU 3초 = 150%
            .privateBytes = 2000,
            .threads = {ThreadSample{.threadId = 1, .name = "Tick#0", .cpu100ns = 2 * kSecond100ns, .contextSwitches = 110},
                        ThreadSample{.threadId = 2, .name = "", .cpu100ns = kSecond100ns / 2, .contextSwitches = 25}},
        };

        const auto delta = ProcessSampler::Diff(prev, now);
        EXPECT_DOUBLE_EQ(delta.seconds, 2.0);
        EXPECT_NEAR(delta.cpuPct, 150.0, 1e-9);
        EXPECT_EQ(delta.privateBytes, 2000u);
        EXPECT_EQ(delta.contextSwitches, 120u);   // 100 + 20

        ASSERT_EQ(delta.threads.size(), 2u);
        // CPU 를 많이 쓴 순서
        EXPECT_EQ(delta.threads[0].threadId, 1u);
        EXPECT_EQ(delta.threads[0].name, "Tick#0");
        EXPECT_NEAR(delta.threads[0].cpuPct, 100.0, 1e-9);
        EXPECT_EQ(delta.threads[0].contextSwitches, 100u);
        EXPECT_NEAR(delta.threads[1].cpuPct, 25.0, 1e-9);
        EXPECT_EQ(delta.threads[1].contextSwitches, 20u);
    }

    TEST(ProcessSamplerTest, NewThreadCountsItsWholeTotalAndWrappedCounterIsHandled)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{
            .at = start,
            .threads = {ThreadSample{.threadId = 7, .cpu100ns = 0, .contextSwitches = 0xFFFF'FFF0u}},
        };
        const ProcessSample now{
            .at = start + 1s,
            .threads = {ThreadSample{.threadId = 7, .cpu100ns = 0, .contextSwitches = 0x10u},   // 32비트가 한 바퀴 돌았다
                        ThreadSample{.threadId = 8, .cpu100ns = kSecond100ns / 10, .contextSwitches = 3}},
        };

        const auto delta = ProcessSampler::Diff(prev, now);
        EXPECT_EQ(delta.contextSwitches, 0x20u + 3u);
        ASSERT_EQ(delta.threads.size(), 2u);
        EXPECT_EQ(delta.threads[0].threadId, 8u);
        EXPECT_NEAR(delta.threads[0].cpuPct, 10.0, 1e-9);
    }

    TEST(ProcessSamplerTest, ThreadThatWentBackwardsIsClampedToZero)
    {
        // 같은 id 가 끝난 스레드에서 새 스레드로 재사용되면 누적이 줄어 보일 수 있다 -- 음수 CPU 를 내지 않는다.
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{.at = start, .threads = {ThreadSample{.threadId = 3, .cpu100ns = kSecond100ns}}};
        const ProcessSample now{.at = start + 1s, .threads = {ThreadSample{.threadId = 3, .cpu100ns = 0}}};

        const auto delta = ProcessSampler::Diff(prev, now);
        ASSERT_EQ(delta.threads.size(), 1u);
        EXPECT_DOUBLE_EQ(delta.threads[0].cpuPct, 0.0);
    }

    TEST(ProcessSamplerTest, SampleOfThisProcessSeesANamedThreadAndPrivateBytes)
    {
        std::atomic<bool> stop{false};
        std::thread worker([&stop]
        {
            ::SetThreadDescription(::GetCurrentThread(), L"SamplerProbe");
            while (!stop.load())
            {
                std::this_thread::sleep_for(1ms);
            }
        });
        std::this_thread::sleep_for(20ms);

        // 프로세스 CPU 시간은 OS 시계 틱(약 15.6ms) 단위로 쌓인다. 막 뜬 테스트 프로세스는 0 일 수 있어 몇 틱만큼 돌려 둔다.
        const auto burnUntil = std::chrono::steady_clock::now() + 100ms;
        volatile uint64_t spin = 0;
        while (std::chrono::steady_clock::now() < burnUntil)
        {
            spin = spin + 1;
        }

        ProcessSampler sampler;
        const auto sample = sampler.Sample();
        stop = true;
        worker.join();

        EXPECT_GT(sample.privateBytes, 0u);
        EXPECT_GT(sample.processCpu100ns, 0);
        ASSERT_FALSE(sample.threads.empty());
        const auto probe = std::ranges::find(sample.threads, std::string{"SamplerProbe"}, &ThreadSample::name);
        EXPECT_NE(probe, sample.threads.end());
        EXPECT_TRUE(std::ranges::any_of(sample.threads, [](const ThreadSample& thread) { return thread.contextSwitches > 0; }));
    }
}
