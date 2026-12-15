#include <gtest/gtest.h>

#include "Server/Core/Src/Metrics/ProcessSampler.h"

namespace
{
    using namespace std::chrono_literals;
    using Core::ProcessSample;
    using Core::ProcessSampler;
    using Core::ThreadSample;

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
            // 2초 동안 CPU 3초 = 150%
            .processCpu100ns = 3 * kSecond100ns,
            .privateBytes = 2000,
            .threads = {ThreadSample{.threadId = 1, .name = "Tick#0", .cpu100ns = 2 * kSecond100ns,
                                     .contextSwitches = 110},
                        ThreadSample{.threadId = 2, .name = "", .cpu100ns = kSecond100ns / 2, .contextSwitches = 25}},
        };

        const auto delta = ProcessSampler::Diff(prev, now);
        EXPECT_DOUBLE_EQ(delta.seconds, 2.0);
        EXPECT_NEAR(delta.cpuPct, 150.0, 1e-9);
        EXPECT_EQ(delta.privateBytes, 2000u);
        // 100 + 20
        EXPECT_EQ(delta.contextSwitches, 120u);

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
            // 32비트가 한 바퀴 돌았다
            .threads = {ThreadSample{.threadId = 7, .cpu100ns = 0, .contextSwitches = 0x10u},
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
        // id·생성 시각이 같은 스레드다(id 재사용은 ProcessSamplerReuseTest).
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{.at = start, .threads = {ThreadSample{.threadId = 3, .cpu100ns = kSecond100ns}}};
        const ProcessSample now{.at = start + 1s, .threads = {ThreadSample{.threadId = 3, .cpu100ns = 0}}};

        const auto delta = ProcessSampler::Diff(prev, now);
        ASSERT_EQ(delta.threads.size(), 1u);
        EXPECT_DOUBLE_EQ(delta.threads[0].cpuPct, 0.0);
    }

    TEST(ProcessSamplerTest, SampleOfThisProcessSeesANamedThreadAndPrivateBytes)
    {
        std::atomic<bool> shouldStop{false};
        std::thread worker([&shouldStop]
        {
            ::SetThreadDescription(::GetCurrentThread(), L"SamplerProbe");
            while (!shouldStop.load())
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
        shouldStop = true;
        worker.join();

        EXPECT_GT(sample.privateBytes, 0u);
        EXPECT_GT(sample.processCpu100ns, 0);
        ASSERT_FALSE(sample.threads.empty());
        const auto probe = std::ranges::find(sample.threads, std::string{"SamplerProbe"}, &ThreadSample::name);
        EXPECT_NE(probe, sample.threads.end());
        EXPECT_TRUE(std::ranges::any_of(sample.threads, [](const ThreadSample& thread)
        {
            return thread.contextSwitches > 0;
        }));
    }
}

namespace
{
    using namespace std::chrono_literals;
    using Core::ProcessSample;
    using Core::ProcessSampler;
    using Core::ThreadSample;

    // 끝난 스레드의 id 를 새 스레드가 받으면 누적이 줄어도 한 바퀴가 아니라 새 스레드다(생성 시각이 다르다).
    TEST(ProcessSamplerReuseTest, ReusedThreadIdIsANewThreadNotAWrap)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{.at = start,
            .threads = {ThreadSample{.threadId = 7, .createTime100ns = 111, .cpu100ns = 500, .contextSwitches = 1000}}};
        const ProcessSample now{.at = start + 1s,
            .threads = {ThreadSample{.threadId = 7, .createTime100ns = 222, .cpu100ns = 10, .contextSwitches = 5}}};

        const auto delta = ProcessSampler::Diff(prev, now);
        EXPECT_EQ(delta.contextSwitches, 5u);
        ASSERT_EQ(delta.threads.size(), 1u);
        EXPECT_EQ(delta.threads[0].contextSwitches, 5u);
        EXPECT_GT(delta.threads[0].cpuPct, 0.0);
    }

    TEST(ProcessSamplerReuseTest, SameThreadWithASmallerCounterIsAWrap)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        const ProcessSample prev{.at = start,
            .threads = {ThreadSample{.threadId = 7, .createTime100ns = 111, .contextSwitches = 0xFFFF'FFF0u}}};
        const ProcessSample now{.at = start + 1s,
            .threads = {ThreadSample{.threadId = 7, .createTime100ns = 111, .contextSwitches = 0x10u}}};
        EXPECT_EQ(ProcessSampler::Diff(prev, now).contextSwitches, 0x20u);
    }

    TEST(ProcessSamplerReuseTest, ThreadNamedAfterTheFirstSampleIsSeenByName)
    {
        std::atomic<int32_t> stage{0};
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
        // 이름 붙이기 전
        static_cast<void>(sampler.Sample());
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

    TEST(ProcessSamplerReuseTest, ThreadWithoutANameIsNotReadEverySample)
    {
        std::atomic<bool> shouldStop{false};
        std::thread unnamed([&shouldStop]
        {
            while (!shouldStop.load())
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
        for (int32_t index = 0; index < 3; ++index)
        {
            static_cast<void>(sampler.Sample());
        }
        shouldStop = true;
        unnamed.join();
        EXPECT_EQ(sampler.NameReadCount(), readsAfterFirst) << "이름 없는 스레드를 표본마다 다시 읽었다";
    }
}

// OS 표본이 실패한 회차(스레드 목록이 빈 표본)를 낀 차이에서 스레드 평생 누적이 한 회차 몫으로 튀면 안 된다.
namespace
{
    using namespace std::chrono_literals;

    // 1시간(100ns 단위) -- 몇 시간 띄운 서버의 스레드 누적
    constexpr int64_t kHour100ns = 36'000'000'000;

    TEST(ProcessSamplerFailedSampleTest, DiffAfterAFailedSampleHasNoThreadDeltas)
    {
        const auto start = std::chrono::steady_clock::time_point{} + 100s;
        // 스레드 목록을 못 읽은 표본
        const Core::ProcessSample failed{.at = start, .processCpu100ns = 0};
        const Core::ProcessSample now{
            .at = start + 1s,
            // 1초 동안 CPU 1초 = 100%
            .processCpu100ns = 10'000'000,
            .threads = {Core::ThreadSample{.threadId = 1, .createTime100ns = 1, .name = "Tick#0",
                                           .cpu100ns = kHour100ns, .contextSwitches = 5'000'000}},
        };

        const auto delta = Core::ProcessSampler::Diff(failed, now);
        EXPECT_NEAR(delta.cpuPct, 100.0, 1e-9) << "프로세스 CPU 는 GetProcessTimes 라 실패 표본에서도 맞다";
        EXPECT_TRUE(delta.threads.empty()) << "앞 표본에 스레드가 없으면 이 회차 스레드 값은 비운다(다음 회차의 기준점)";
        EXPECT_EQ(delta.contextSwitches, 0u) << "평생 누적이 한 회차 몫으로 튀었다";
        for (const auto& thread : delta.threads)
        {
            EXPECT_LT(thread.cpuPct, 1000.0) << thread.name << " 스레드 CPU 가 평생 누적으로 튀었다";
        }

        // 실패 표본이 뒤에 와도(이번 회차 실패) 스레드 줄은 비고 문맥 전환은 0 이다.
        const auto toFailed = Core::ProcessSampler::Diff(
            now, Core::ProcessSample{.at = start + 2s, .processCpu100ns = 20'000'000});
        EXPECT_TRUE(toFailed.threads.empty());
        EXPECT_EQ(toFailed.contextSwitches, 0u);
    }
}
