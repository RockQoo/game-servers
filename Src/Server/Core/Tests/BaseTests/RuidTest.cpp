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
        EXPECT_FALSE(reserved.Initialize(Core::kNodeIdReserved));
        EXPECT_FALSE(reserved.Initialized());

        RuidGenerator tooLarge;
        EXPECT_FALSE(tooLarge.Initialize(static_cast<uint32_t>(Core::kNodeMask) + 1));

        RuidGenerator maxNode;
        EXPECT_TRUE(maxNode.Initialize(static_cast<uint32_t>(Core::kNodeMask)));
    }

    // 재초기화를 허용하면 같은 밀리초의 시퀀스를 0부터 다시 발급해 이미 나간 id 와 겹친다.
    TEST(RuidGeneratorTest, InitializeSucceedsOnlyOnce)
    {
        RuidGenerator generator;
        EXPECT_TRUE(generator.Initialize(5));
        EXPECT_FALSE(generator.Initialize(6));
        EXPECT_EQ(generator.NodeId(), 5u);
    }

    TEST(RuidGeneratorTest, IdsArePositiveStrictlyIncreasingAndCarryNode)
    {
        RuidGenerator generator;
        ASSERT_TRUE(generator.Initialize(37));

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
        ASSERT_TRUE(generator.Initialize(1));
        const auto before = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::system_clock::now().time_since_epoch()).count();
        const RUID id = generator.Next();
        const auto after = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch()).count();

        const auto stamp = Ruid::TimestampMsOf(id);
        EXPECT_GE(stamp, before);
        EXPECT_LE(stamp, after);
    }

    // 여러 스레드가 동시에 발급해도 하나도 겹치지 않는다(CAS 하나로 밀리초·시퀀스를 같이 갱신한다).
    TEST(RuidGeneratorTest, ConcurrentNextNeverDuplicates)
    {
        constexpr int32_t kThreads = 8;
        constexpr int32_t kPerThread = 50'000;
        RuidGenerator generator;
        ASSERT_TRUE(generator.Initialize(2));

        std::vector<std::vector<RUID>> perThread(kThreads);
        std::vector<std::thread> threads;
        for (int32_t t = 0; t < kThreads; ++t)
        {
            threads.emplace_back([&, t] {
                auto& ids = perThread[static_cast<size_t>(t)];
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

        std::vector<RUID> all;
        for (const auto& ids : perThread)
        {
            // 한 스레드 안에서는 발급 순서대로 커진다
            ASSERT_TRUE(std::ranges::is_sorted(ids));
            all.insert(all.end(), ids.begin(), ids.end());
        }
        std::ranges::sort(all);
        EXPECT_EQ(std::ranges::adjacent_find(all), all.end()) << "중복 id 가 있다";
        EXPECT_EQ(all.size(), size_t{kThreads} * kPerThread);
    }

    // 노드가 다르면 같은 밀리초·같은 시퀀스여도 id 가 다르다(대역을 나눈 이유).
    TEST(RuidGeneratorTest, DifferentNodesNeverCollide)
    {
        RuidGenerator a;
        RuidGenerator b;
        ASSERT_TRUE(a.Initialize(1));
        ASSERT_TRUE(b.Initialize(2));

        std::unordered_set<RUID> seen;
        for (int32_t i = 0; i < 20'000; ++i)
        {
            ASSERT_TRUE(seen.insert(a.Next()).second);
            ASSERT_TRUE(seen.insert(b.Next()).second);
        }
    }

    TEST(RuidTest, DecodeAndDescribe)
    {
        // 기준 시각 + 1000ms, 노드 3, 시퀀스 7
        constexpr RUID id = (int64_t{1000} << (Core::kNodeBits + Core::kSequenceBits)) |
                            (int64_t{3} << Core::kSequenceBits) | 7;
        static_assert(Ruid::TimestampMsOf(id) == Core::kEpochMs + 1000);
        static_assert(Ruid::NodeIdOf(id) == 3);
        static_assert(Ruid::SequenceOf(id) == 7);

        const auto text = Ruid::Describe(id);
        EXPECT_NE(text.find("2026-01-01 00:00:01.000"), std::string::npos) << text;
        EXPECT_NE(text.find("node=3"), std::string::npos) << text;
        EXPECT_NE(text.find("seq=7"), std::string::npos) << text;
    }
}
