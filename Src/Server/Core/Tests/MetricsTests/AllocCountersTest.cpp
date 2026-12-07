#include <gtest/gtest.h>

#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace
{
    using Core::AllocCounters;
    using Core::EAllocSite;

    [[nodiscard]] uint64_t At(const AllocCounters::Values& values, const EAllocSite site)
    {
        return values[static_cast<size_t>(site)];
    }

    TEST(AllocCountersTest, DisabledByDefaultAndCountsNothing)
    {
        AllocCounters counters;
        EXPECT_FALSE(counters.IsEnabled());

        counters.Add(EAllocSite::RecvPayload, 5);
        counters.Add(EAllocSite::Db);

        const auto values = counters.Take();
        for (const auto value : values)
        {
            EXPECT_EQ(value, 0u);
        }
    }

    TEST(AllocCountersTest, EnabledCountsEachSiteExactlyAndTakeResets)
    {
        AllocCounters counters;
        counters.SetEnabled(true);

        counters.Add(EAllocSite::RecvPayload, 3);
        counters.Add(EAllocSite::RecvPayload);
        counters.Add(EAllocSite::LaneMessage, 2);
        counters.Add(EAllocSite::Entity);

        const auto first = counters.Take();
        EXPECT_EQ(At(first, EAllocSite::RecvPayload), 4u);
        EXPECT_EQ(At(first, EAllocSite::LaneMessage), 2u);
        EXPECT_EQ(At(first, EAllocSite::Entity), 1u);
        EXPECT_EQ(At(first, EAllocSite::SendFrame), 0u);

        // 읽은 구간은 비운다.
        const auto second = counters.Take();
        EXPECT_EQ(At(second, EAllocSite::RecvPayload), 0u);
        EXPECT_EQ(At(second, EAllocSite::LaneMessage), 0u);
    }

    TEST(AllocCountersTest, TurningOffStopsCountingButKeepsWhatWasCounted)
    {
        AllocCounters counters;
        counters.SetEnabled(true);
        counters.Add(EAllocSite::Session);
        counters.SetEnabled(false);
        counters.Add(EAllocSite::Session, 10);

        EXPECT_EQ(At(counters.Take(), EAllocSite::Session), 1u);
    }

    TEST(AllocCountersTest, ConcurrentAddsAreNotLost)
    {
        AllocCounters counters;
        counters.SetEnabled(true);

        constexpr int kThreads = 8;
        constexpr int kPerThread = 20'000;
        std::vector<std::thread> threads;
        for (int index = 0; index < kThreads; ++index)
        {
            threads.emplace_back([&counters]
            {
                for (int count = 0; count < kPerThread; ++count)
                {
                    counters.Add(EAllocSite::SendFrame);
                }
            });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }

        EXPECT_EQ(At(counters.Take(), EAllocSite::SendFrame), static_cast<uint64_t>(kThreads) * kPerThread);
    }

    TEST(AllocCountersTest, EverySiteHasAName)
    {
        for (size_t index = 0; index < Core::kAllocSiteCount; ++index)
        {
            EXPECT_NE(Core::ToString(static_cast<EAllocSite>(index)), "?") << index;
        }
    }
}
