#include <gtest/gtest.h>

#include "Server/Core/Src/Base/RUID.h"

namespace
{
    using Core::RUID;
    using Core::Ruid;
    using Core::RuidGenerator;

    TEST(RuidGeneratorTest, InitializeRejectsReservedAndOutOfRangeNode)
    {
        RuidGenerator reserved;
        EXPECT_FALSE(reserved.TryInitialize(Core::kNodeIdReserved));
        EXPECT_FALSE(reserved.IsInitialized());

        RuidGenerator tooLarge;
        EXPECT_FALSE(tooLarge.TryInitialize(static_cast<uint32_t>(Core::kNodeMask) + 1));

        RuidGenerator maxNode;
        EXPECT_TRUE(maxNode.TryInitialize(static_cast<uint32_t>(Core::kNodeMask)));
    }

    // 재초기화를 허용하면 같은 밀리초의 시퀀스를 0부터 다시 발급해 이미 나간 id 와 겹친다.
    TEST(RuidGeneratorTest, InitializeSucceedsOnlyOnce)
    {
        RuidGenerator generator;
        EXPECT_TRUE(generator.TryInitialize(5));
        EXPECT_FALSE(generator.TryInitialize(6));
        EXPECT_EQ(generator.NodeId(), 5u);
    }

    TEST(RuidGeneratorTest, IdsArePositiveStrictlyIncreasingAndCarryNode)
    {
        RuidGenerator generator;
        ASSERT_TRUE(generator.TryInitialize(37));

        RUID previous = 0;
        for (int32_t i = 0; i < 100'000; ++i)
        {
            const RUID id = generator.Next();
            ASSERT_GT(id, previous) << "i=" << i;
            ASSERT_EQ(Ruid::NodeIdOf(id), 37u);
            previous = id;
        }
    }

    TEST(RuidGeneratorTest, TimestampDecodesToNow)
    {
        RuidGenerator generator;
        ASSERT_TRUE(generator.TryInitialize(1));
        const auto before = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
        const RUID id = generator.Next();
        const auto after = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch()).count();

        const auto stamp = Ruid::TimestampMsOf(id);
        EXPECT_GE(stamp, before);
        EXPECT_LE(stamp, after);
    }

    TEST(RuidGeneratorTest, ConcurrentNextNeverDuplicates)
    {
        constexpr int32_t kThreads = 8;
        constexpr int32_t kPerThread = 50'000;
        RuidGenerator generator;
        ASSERT_TRUE(generator.TryInitialize(2));

        std::vector<std::vector<RUID>> perThreadIds(kThreads);
        std::vector<std::thread> threads;
        for (int32_t t = 0; t < kThreads; ++t)
        {
            threads.emplace_back([&, t] {
                auto& ids = perThreadIds[static_cast<size_t>(t)];
                ids.reserve(kPerThread);
                for (int32_t i = 0; i < kPerThread; ++i)
                {
                    ids.push_back(generator.Next());
                }
            });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }

        std::vector<RUID> allIds;
        for (const auto& ids : perThreadIds)
        {
            ASSERT_TRUE(std::ranges::is_sorted(ids));
            allIds.insert(allIds.end(), ids.begin(), ids.end());
        }
        std::ranges::sort(allIds);
        EXPECT_EQ(std::ranges::adjacent_find(allIds), allIds.end()) << "중복 id 가 있다";
        EXPECT_EQ(allIds.size(), size_t{kThreads} * kPerThread);
    }

    TEST(RuidGeneratorTest, DifferentNodesNeverCollide)
    {
        RuidGenerator a;
        RuidGenerator b;
        ASSERT_TRUE(a.TryInitialize(1));
        ASSERT_TRUE(b.TryInitialize(2));

        std::unordered_set<RUID> seenIds;
        for (int32_t i = 0; i < 20'000; ++i)
        {
            ASSERT_TRUE(seenIds.insert(a.Next()).second);
            ASSERT_TRUE(seenIds.insert(b.Next()).second);
        }
    }

    TEST(RuidTest, DecodeAndDescribe)
    {
        // 기준 시각 + 1000ms, 노드 3, 시퀀스 7
        constexpr RUID kId = (int64_t{1000} << (Core::kNodeBits + Core::kSequenceBits)) |
                            (int64_t{3} << Core::kSequenceBits) | 7;
        static_assert(Ruid::TimestampMsOf(kId) == Core::kEpochMs + 1000);
        static_assert(Ruid::NodeIdOf(kId) == 3);
        static_assert(Ruid::SequenceOf(kId) == 7);

        const auto text = Ruid::Describe(kId);
        EXPECT_NE(text.find("2026-01-01 00:00:01.000"), std::string::npos) << text;
        EXPECT_NE(text.find("node=3"), std::string::npos) << text;
        EXPECT_NE(text.find("seq=7"), std::string::npos) << text;
    }
}
