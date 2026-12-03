#include <gtest/gtest.h>

#include "Server/Core/Src/Sync/RwLocked.h"

namespace
{
    using Core::RwLocked;

    struct Account
    {
        int64_t gold{};
        std::vector<int32_t> items;
    };

    TEST(RwLockedTest, ConstructorForwardsArgumentsToValue)
    {
        const RwLocked<std::vector<int32_t>> values(3, 7);

        const auto read = values.RLock();
        EXPECT_EQ(read->size(), 3u);
        EXPECT_EQ((*read)[2], 7);
    }

    TEST(RwLockedTest, WriteIsVisibleToLaterRead)
    {
        RwLocked<Account> account;
        {
            auto write = account.WLock();
            write->gold = 100;
            write->items.push_back(1);
        }

        EXPECT_EQ(account->gold, 100);
        EXPECT_EQ(account.RLock()->items.size(), 1u);
    }

    // 같은 스레드에서 읽기 안에서 다시 읽기: 재귀 가드가 두 번째 잠금을 건너뛴다(shared_mutex 재진입은 UB).
    TEST(RwLockedTest, NestedReadOnSameThreadDoesNotDeadlock)
    {
        const RwLocked<Account> account;
        const auto outer = account.RLock();
        const auto inner = account.RLock();
        EXPECT_EQ(outer->gold, inner->gold);
    }

    // 쓰기 안에서 읽기와 쓰기(같은 객체): 이미 독점으로 잡았으므로 둘 다 건너뛴다.
    TEST(RwLockedTest, ReadAndWriteInsideWriteOnSameThreadDoNotDeadlock)
    {
        RwLocked<Account> account;
        auto outer = account.WLock();
        outer->gold = 5;
        {
            const auto innerRead = account.RLock();
            EXPECT_EQ(innerRead->gold, 5);
        }
        {
            auto innerWrite = account.WLock();
            innerWrite->gold = 6;
        }
        EXPECT_EQ(outer->gold, 6);
    }

    // 서로 다른 두 객체를 겹쳐 잡은 뒤 풀어도 재귀 가드 스택이 어긋나지 않는다.
    TEST(RwLockedTest, TwoDifferentObjectsCanBeHeldTogether)
    {
        RwLocked<Account> first;
        RwLocked<Account> second;
        {
            auto a = first.WLock();
            auto b = second.WLock();
            a->gold = 1;
            b->gold = 2;
        }
        // 다른 스레드가 바로 잡을 수 있어야 한다 = 둘 다 풀렸다.
        std::thread other([&] {
            auto a = first.WLock();
            auto b = second.WLock();
            a->gold += 10;
            b->gold += 10;
        });
        other.join();
        EXPECT_EQ(first->gold, 11);
        EXPECT_EQ(second->gold, 12);
    }

    // 여러 스레드가 동시에 쓰기를 해도 증가가 하나도 사라지지 않는다.
    TEST(RwLockedTest, ConcurrentWritersDoNotLoseUpdates)
    {
        constexpr int32_t kThreads = 8;
        constexpr int32_t kPerThread = 20'000;
        RwLocked<Account> account;

        std::vector<std::thread> threads;
        for (int32_t t = 0; t < kThreads; ++t)
        {
            threads.emplace_back([&] {
                for (int32_t i = 0; i < kPerThread; ++i)
                {
                    auto write = account.WLock();
                    ++write->gold;
                }
            });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }

        EXPECT_EQ(account->gold, int64_t{kThreads} * kPerThread);
    }

    // 읽기끼리는 서로 막지 않는다: 한 스레드가 읽기를 쥔 동안 다른 스레드도 읽기를 잡을 수 있다.
    TEST(RwLockedTest, ReadersDoNotBlockEachOther)
    {
        const RwLocked<Account> account;
        std::atomic<bool> otherEntered{false};

        const auto held = account.RLock();
        std::thread other([&] {
            const auto read = account.RLock();
            otherEntered = true;
        });
        other.join();  // 막혔다면 여기서 영원히 기다린다

        EXPECT_TRUE(otherEntered);
    }

    // 쓰기는 읽기가 다 풀릴 때까지 기다린다.
    TEST(RwLockedTest, WriterWaitsForReader)
    {
        RwLocked<Account> account;
        std::atomic<bool> writerDone{false};
        std::atomic<bool> readerHolding{false};
        std::atomic<bool> releaseReader{false};

        // ReadLock 은 옮길 수 없어서 쥐는 쪽을 스레드 하나로 둔다.
        std::thread reader([&] {
            const auto read = account.RLock();
            readerHolding = true;
            while (!releaseReader)
            {
                std::this_thread::yield();
            }
        });
        while (!readerHolding)
        {
            std::this_thread::yield();
        }

        std::thread writer([&] {
            auto write = account.WLock();
            write->gold = 1;
            writerDone = true;
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EXPECT_FALSE(writerDone) << "읽기를 쥐고 있는 동안 쓰기가 들어왔다";

        releaseReader = true;
        reader.join();
        writer.join();
        EXPECT_TRUE(writerDone);
        EXPECT_EQ(account->gold, 1);
    }

    // 읽기 안에서 같은 객체 쓰기(shared -> unique 승급)는 교착이 되므로 그 자리에서 프로세스를 멈춘다.
    TEST(RwLockedDeathTest, UpgradeFromReadToWriteAborts)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_DEATH(
            {
                RwLocked<Account> account;
                const auto read = std::as_const(account).RLock();
                auto write = account.WLock();
            },
            "");
    }
}
