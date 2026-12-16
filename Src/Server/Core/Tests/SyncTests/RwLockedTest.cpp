#include <gtest/gtest.h>

#include <barrier>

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

        EXPECT_EQ(values->size(), 3u);
        EXPECT_EQ(values->at(2), 7);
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

    // 재귀 가드가 두 번째 잠금을 건너뛴다(shared_mutex 재진입은 UB).
    TEST(RwLockedTest, NestedReadOnSameThreadDoesNotDeadlock)
    {
        const RwLocked<Account> account;
        const auto outer = account.RLock();
        const auto inner = account.RLock();
        EXPECT_EQ(outer->gold, inner->gold);
    }

    // 이미 독점으로 잡았으므로 재귀 가드가 둘 다 건너뛴다.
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

    TEST(RwLockedTest, ReadersDoNotBlockEachOther)
    {
        const RwLocked<Account> account;
        std::atomic<bool> hasOtherEntered{false};

        const auto held = account.RLock();
        std::thread other([&] {
            const auto read = account.RLock();
            hasOtherEntered = true;
        });
        // 막혔다면 여기서 영원히 기다린다
        other.join();

        EXPECT_TRUE(hasOtherEntered);
    }

    TEST(RwLockedTest, WriterWaitsForReader)
    {
        RwLocked<Account> account;
        std::atomic<bool> isWriterDone{false};
        std::atomic<bool> isReaderHolding{false};
        std::atomic<bool> shouldReleaseReader{false};

        // ReadLock 은 옮길 수 없어서 쥐는 쪽을 스레드 하나로 둔다.
        std::thread reader([&] {
            const auto read = account.RLock();
            isReaderHolding = true;
            while (!shouldReleaseReader)
            {
                std::this_thread::yield();
            }
        });
        while (!isReaderHolding)
        {
            std::this_thread::yield();
        }

        std::thread writer([&] {
            auto write = account.WLock();
            write->gold = 1;
            isWriterDone = true;
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EXPECT_FALSE(isWriterDone) << "읽기를 쥐고 있는 동안 쓰기가 들어왔다";

        shouldReleaseReader = true;
        reader.join();
        writer.join();
        EXPECT_TRUE(isWriterDone);
        EXPECT_EQ(account->gold, 1);
    }

    // 한 식 안의 잠금 두 개: 프록시는 임시 객체라 식 끝까지 살고, C++17 부터 "어느 함수인가"(a.RLock()->Plus)를 인자보다
    // 먼저 계산하므로 a.RLock()->Plus(b.WLock()->Get()) 은 a 를 쥔 채 b 를 잠근다. 두 스레드가 반대 방향이면 교착이다.
    // 교착은 풀 수 없어 death test 자식에서 돌리고 시간 안에 안 끝나면 kDeadlocked 로 끝낸다. 자세히: Docs/rwlock-read-deadlock.html
    struct Box
    {
        int64_t value{1};

        [[nodiscard]] int64_t Get() const { return value; }
        [[nodiscard]] int64_t Plus(const int64_t other) const { return value + other; }
    };

    constexpr int32_t kDeadlocked = 42;

    // body(자기 쪽, 상대 쪽, 만남)를 두 스레드가 반대 방향으로 돌린다. 2초 안에 둘 다 끝나면 0, 아니면 kDeadlocked.
    template <typename TBody>
    [[noreturn]] void RunCrossedAndExit(TBody body)
    {
        // 교착한 스레드가 계속 쥐고 있으므로 일부러 해제하지 않는다
        auto* const first = new RwLocked<Box>();
        auto* const second = new RwLocked<Box>();
        auto* const meet = new std::barrier<>(2);
        auto* const done = new std::atomic<int32_t>{0};
        std::thread([=] { body(*first, *second, *meet); ++*done; }).detach();
        std::thread([=] { body(*second, *first, *meet); ++*done; }).detach();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (done->load() < 2 && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::_Exit(done->load() == 2 ? 0 : kDeadlocked);
    }

    // 둘 다 자기 쪽 읽기를 쥔 채 만난 뒤 상대 쪽 쓰기를 기다린다.
    TEST(RwLockedDeathTest, ReadAndWriteProxiesInOneExpressionDeadlockAcrossTwoThreads)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(RunCrossedAndExit([](const RwLocked<Box>& mine, RwLocked<Box>& theirs, std::barrier<>& meet)
                    {
                        // lock-ok: 교착 재현 테스트
                        (void)mine.RLock()->Plus(
                            (meet.arrive_and_wait(), theirs.WLock()->Get()));
                    }),
                    ::testing::ExitedWithCode(kDeadlocked), "");
    }

    // -> 만 써도 같다(RwLocked::operator-> 도 읽기 프록시를 만든다). 조건식 a->X() && b->Y() 도 이 모양이다.
    TEST(RwLockedDeathTest, ArrowReadInsideArgumentOfAnotherArrowDeadlocksWhenTheOtherSideWrites)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(RunCrossedAndExit([](const RwLocked<Box>& mine, RwLocked<Box>& theirs, std::barrier<>& meet)
                    {
                        // lock-ok: 교착 재현 테스트
                        (void)mine->Plus((meet.arrive_and_wait(), theirs.WLock()->Get()));
                    }),
                    ::testing::ExitedWithCode(kDeadlocked), "");
    }

    // barrier 없이 되풀이만 해도 교착한다(위 barrier 는 재현을 확실히 하려는 것이지 교착의 조건이 아니다).
    // 이 테스트만 타이밍에 기댄다: 두 스레드가 겹치지 않는 기계에서는 실패할 수 있다("재현 못 함"이지 "안전함"이 아니다).
    TEST(RwLockedDeathTest, ReadAndWriteProxiesInOneExpressionDeadlockEvenWithoutMeeting)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(RunCrossedAndExit([](const RwLocked<Box>& mine, RwLocked<Box>& theirs, std::barrier<>&)
                    {
                        for (int32_t i = 0; i < 1'000'000; ++i)
                        {
                            // lock-ok: 교착 재현 테스트
                            (void)mine.RLock()->Plus(theirs.WLock()->Get());
                        }
                    }),
                    ::testing::ExitedWithCode(kDeadlocked), "");
    }

    // 매개변수 안이 읽기뿐이어도(a->Plus(b->Get())) 다른 스레드가 쓰기를 기다리고 있으면 교착하는가.
    // 스레드 1·2 가 a·b 를 읽기로 쥔 채 멈춘 사이 쓰기 둘(변수로 받은 평범한 쓰기)이 b·a 에 줄을 선다. 그 뒤 1·2 가 상대 쪽을 읽는다.
    [[noreturn]] void RunReadInsideReadAndExit(const bool hasQueuedWriters)
    {
        auto* const first = new RwLocked<Box>();
        auto* const second = new RwLocked<Box>();
        // 읽기 둘 + 감독
        auto* const holding = new std::barrier<>(3);
        auto* const go = new std::atomic<bool>{false};
        auto* const done = new std::atomic<int32_t>{0};
        const auto reader = [=](const RwLocked<Box>& mine, const RwLocked<Box>& theirs)
        {
            // lock-ok: 교착 재현 테스트
            (void)mine->Plus((holding->arrive_and_wait(), go->wait(false), theirs->Get()));
            ++*done;
        };
        const auto writer = [=](RwLocked<Box>& target)
        {
            auto lock = target.WLock();
            ++lock->value;
            ++*done;
        };
        std::thread(reader, std::cref(*first), std::cref(*second)).detach();
        std::thread(reader, std::cref(*second), std::cref(*first)).detach();
        // 둘 다 자기 쪽 읽기를 쥐었다
        holding->arrive_and_wait();
        if (hasQueuedWriters)
        {
            // 1 이 읽으려는 b 에 쓰기가 줄을 선다
            std::thread(writer, std::ref(*second)).detach();
            // 2 가 읽으려는 a 에 쓰기가 줄을 선다
            std::thread(writer, std::ref(*first)).detach();
        }
        const int32_t expected = hasQueuedWriters ? 4 : 2;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        go->store(true);
        go->notify_all();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (done->load() < expected && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::_Exit(done->load() == expected ? 0 : kDeadlocked);
    }

    TEST(RwLockedDeathTest, ReadInsideReadDeadlocksWhenWritersAreQueued)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(RunReadInsideReadAndExit(true), ::testing::ExitedWithCode(kDeadlocked), "");
    }

    // 대조: 쓰기가 줄을 서지 않으면 읽기끼리는 막지 않아 끝난다.
    TEST(RwLockedDeathTest, ReadInsideReadFinishesWithoutWriters)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(RunReadInsideReadAndExit(false), ::testing::ExitedWithCode(0), "");
    }

    // 대조: 같은 일을 문장 둘로 나누면 만날 때 아무것도 쥐고 있지 않아 끝난다.
    TEST(RwLockedDeathTest, SameWorkSplitIntoTwoStatementsFinishes)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(RunCrossedAndExit([](const RwLocked<Box>& mine, RwLocked<Box>& theirs, std::barrier<>& meet)
                    {
                        meet.arrive_and_wait();
                        const auto other = theirs.WLock()->Get();
                        (void)mine.RLock()->Plus(other);
                    }),
                    ::testing::ExitedWithCode(0), "");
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

    void LockOnePastTheDepthLimit()
    {
        Core::RecursionGuard guard;
        std::array<std::shared_mutex, Core::kMaxLockDepth> heldMutexes;
        for (auto& mutex : heldMutexes)
        {
            (void)guard.LockShared(mutex);
        }
        std::shared_mutex extra;
        (void)guard.LockShared(extra);
    }

    // 한도를 넘는 잠금은 잠그기 전에 멈춘다(잠근 뒤 던지면 그 mutex 가 잠긴 채 남는다).
    TEST(RwLockedDeathTest, LockingPastTheDepthLimitAborts)
    {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_DEATH(LockOnePastTheDepthLimit(), "");
    }

    // 잡은 순서와 다르게 풀어도 다음 잠금이 건너뛰지 않는다(optional 이나 힙에 둔 잠금을 다른 순서로 놓을 때).
    TEST(RecursionGuardTest, OutOfOrderUnlockDoesNotSkipTheNextLock)
    {
        Core::RecursionGuard guard;
        std::shared_mutex a;
        std::shared_mutex b;
        auto* const lockedA = guard.LockShared(a);
        auto* const lockedB = guard.LockShared(b);
        guard.UnlockShared(lockedA);
        auto* const again = guard.LockShared(a);
        const bool canOtherWrite = a.try_lock();
        if (canOtherWrite)
        {
            a.unlock();
        }
        guard.UnlockShared(again);
        guard.UnlockShared(lockedB);
        EXPECT_NE(again, nullptr) << "풀린 a 를 '이미 쥔 것'으로 보고 잠그지 않았다";
        EXPECT_FALSE(canOtherWrite) << "다시 잡았다는 a 를 다른 쪽이 독점으로 잡을 수 있다";
    }
}
