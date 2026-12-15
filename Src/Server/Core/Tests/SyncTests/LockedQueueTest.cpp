#include <gtest/gtest.h>

#include "Server/Core/Src/Sync/LockedQueue.h"

namespace
{
    using Core::LockedQueue;

    // 여러 스레드가 넣은 것이 빠짐없이 한 번씩 나오고, 같은 스레드가 넣은 것은 넣은 순서대로다.
    TEST(LockedQueueTest, TakeAllReturnsEveryPushOnceInPushOrderPerThread)
    {
        constexpr int32_t kThreads = 4;
        constexpr int32_t kPerThread = 1000;
        LockedQueue<std::pair<int32_t, int32_t>> queue;

        std::vector<std::pair<int32_t, int32_t>> takenItems;
        {
            std::vector<std::jthread> threads;
            for (int32_t thread = 0; thread < kThreads; ++thread)
            {
                threads.emplace_back([&queue, thread]
                {
                    for (int32_t i = 0; i < kPerThread; ++i)
                    {
                        queue.Push(thread, i);
                    }
                });
            }
            for (int32_t round = 0; round < 100; ++round)
            {
                std::ranges::move(queue.TakeAll(), std::back_inserter(takenItems));
            }
        }
        std::ranges::move(queue.TakeAll(), std::back_inserter(takenItems));

        ASSERT_EQ(takenItems.size(), static_cast<size_t>(kThreads * kPerThread));
        std::array<int32_t, kThreads> nextValues{};
        for (const auto& [thread, i] : takenItems)
        {
            EXPECT_EQ(i, nextValues.at(thread)++);
        }
        EXPECT_TRUE(queue.TakeAll().empty());
    }
}
