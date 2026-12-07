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
        // 같은 스레드(id·생성 시각이 같다)의 CPU 누적이 줄어 보여도 음수 CPU 를 내지 않는다(id 재사용은 생성 시각으로 가른다 -- 아래 ReuseTest).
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

namespace
{
    using namespace std::chrono_literals;
    using Core::ProcessSample;
    using Core::ProcessSampler;
    using Core::ThreadSample;

    // 12-07 리뷰 C1-01 재현: 끝난 스레드의 id 를 새 스레드가 받아 누적이 줄면 32비트 한 바퀴가 아니라 새 스레드다(생성 시각이 다르다).
    // 수정 전에는 id 로만 짝지어 문맥 전환이 4294966301, 새 스레드 CPU 가 0 으로 나왔다.
    TEST(ProcessSamplerReuseTest, ReusedThreadIdIsANewThreadNotAWrap)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{.at = start, .threads = {ThreadSample{.threadId = 7, .createTime100ns = 111, .cpu100ns = 500, .contextSwitches = 1000}}};
        const ProcessSample now{.at = start + 1s, .threads = {ThreadSample{.threadId = 7, .createTime100ns = 222, .cpu100ns = 10, .contextSwitches = 5}}};

        const auto delta = ProcessSampler::Diff(prev, now);
        EXPECT_EQ(delta.contextSwitches, 5u);
        ASSERT_EQ(delta.threads.size(), 1u);
        EXPECT_EQ(delta.threads[0].contextSwitches, 5u);
        EXPECT_GT(delta.threads[0].cpuPct, 0.0);
    }

    // 같은 스레드(생성 시각까지 같다)에서 누적이 줄면 그때만 32비트 한 바퀴다.
    TEST(ProcessSamplerReuseTest, SameThreadWithASmallerCounterIsAWrap)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{.at = start, .threads = {ThreadSample{.threadId = 7, .createTime100ns = 111, .contextSwitches = 0xFFFF'FFF0u}}};
        const ProcessSample now{.at = start + 1s, .threads = {ThreadSample{.threadId = 7, .createTime100ns = 111, .contextSwitches = 0x10u}}};
        EXPECT_EQ(ProcessSampler::Diff(prev, now).contextSwitches, 0x20u);
    }

    // 12-07 리뷰 C1-02 재현: 첫 표본 때 아직 이름이 없던 스레드도 이름을 붙인 뒤의 표본에서는 이름이 보인다(수정 전에는 빈 이름이 캐시됐다).
    TEST(ProcessSamplerReuseTest, ThreadNamedAfterTheFirstSampleIsSeenByName)
    {
        std::atomic<int> stage{0};
        std::atomic<uint32_t> threadId{0};
        std::thread worker([&]
        {
            threadId = ::GetCurrentThreadId();
            stage = 1;
            while (stage.load() == 1)
            {
                std::this_thread::sleep_for(1ms);
            }
            ::SetThreadDescription(::GetCurrentThread(), L"LateName");
            stage = 3;
            while (stage.load() == 3)
            {
                std::this_thread::sleep_for(1ms);
            }
        });
        while (stage.load() != 1)
        {
            std::this_thread::sleep_for(1ms);
        }

        ProcessSampler sampler;
        static_cast<void>(sampler.Sample());   // 이름 붙이기 전
        stage = 2;
        while (stage.load() != 3)
        {
            std::this_thread::sleep_for(1ms);
        }
        const auto sample = sampler.Sample();
        stage = 4;
        worker.join();

        const auto found = std::ranges::find(sample.threads, threadId.load(), &ThreadSample::threadId);
        ASSERT_NE(found, sample.threads.end());
        EXPECT_EQ(found->name, "LateName");
    }

    // 12-07 2차 리뷰 C1-03 재현: 이름이 영영 없는 스레드(ODBC·OS 스레드풀)는 표본마다 OpenThread·GetThreadDescription 을 다시 부르지 않는다.
    // 수정 전에는 빈 이름을 캐시하지 않아 표본마다 이름 없는 스레드 수만큼 다시 읽었다.
    TEST(ProcessSamplerReuseTest, ThreadWithoutANameIsNotReadEverySample)
    {
        std::atomic<bool> stop{false};
        std::thread unnamed([&stop]
        {
            while (!stop.load())
            {
                std::this_thread::sleep_for(1ms);
            }
        });
        // 막 뜬 스레드는 아직 이름을 붙이기 전일 수 있어 다시 읽는다(ThreadNamedAfterTheFirstSampleIsSeenByName). 그 기간을 넘긴다.
        std::this_thread::sleep_for(ProcessSampler::kNameSettleTime + 200ms);

        ProcessSampler sampler;
        static_cast<void>(sampler.Sample());
        const auto readsAfterFirst = sampler.NameReadCount();
        EXPECT_GT(readsAfterFirst, 0u);
        for (int index = 0; index < 3; ++index)
        {
            static_cast<void>(sampler.Sample());
        }
        stop = true;
        unnamed.join();
        EXPECT_EQ(sampler.NameReadCount(), readsAfterFirst) << "이름 없는 스레드를 표본마다 다시 읽었다";
    }
}
