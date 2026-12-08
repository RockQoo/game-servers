#include <gtest/gtest.h>

#include <numeric>
#include <set>

#include "Server/Core/Src/Thread/WorkerPool.h"

namespace
{
    using Core::WorkerPool;

    // 원소마다 정확히 한 번 불렸는지 센다.
    void ExpectEachVisitedOnce(WorkerPool& pool, const size_t count)
    {
        std::vector<std::atomic<int>> visits(count);
        std::vector<size_t> indices(count);
        std::iota(indices.begin(), indices.end(), size_t{0});
        auto visit = [&visits](const size_t& index) noexcept { visits[index].fetch_add(1, std::memory_order_relaxed); };
        pool.ForEach(std::span<size_t>(indices), visit);
        for (size_t index = 0; index < count; ++index)
        {
            ASSERT_EQ(visits[index].load(), 1) << "index " << index << " / count " << count;
        }
    }

    TEST(WorkerPoolTest, VisitsEachItemOnceForManySizes)
    {
        WorkerPool pool(4);
        pool.Start("TestPool");
        for (const size_t count : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, size_t{19}, size_t{20}, size_t{21}, size_t{1000}, size_t{4097}})
        {
            ExpectEachVisitedOnce(pool, count);
        }
    }

    TEST(WorkerPoolTest, ZeroThreadsRunsOnTheCallingThread)
    {
        WorkerPool pool(0);
        pool.Start("TestPool");
        const auto caller = std::this_thread::get_id();
        std::vector<int> items(100);
        bool otherThread = false;
        auto check = [&](int&) noexcept { otherThread = otherThread || std::this_thread::get_id() != caller; };
        pool.ForEach(std::span<int>(items), check);
        EXPECT_FALSE(otherThread);
        ExpectEachVisitedOnce(pool, 100);
    }

    // 시작 전·멈춘 뒤에도 부른 스레드가 혼자 끝낸다(멈춘 풀을 기다리며 서지 않는다).
    TEST(WorkerPoolTest, RunsOnTheCallerBeforeStartAndAfterStop)
    {
        WorkerPool pool(4);
        ExpectEachVisitedOnce(pool, 500);
        pool.Start("TestPool");
        ExpectEachVisitedOnce(pool, 500);
        pool.Stop();
        ExpectEachVisitedOnce(pool, 500);
    }

    // 존 두 개의 TICK 레인이 한 풀을 같이 쓰는 모양: 서로의 일을 섞거나 먼저 돌아오지 않는다.
    TEST(WorkerPoolTest, ConcurrentCallersEachGetTheirOwnItems)
    {
        WorkerPool pool(3);
        pool.Start("TestPool");
        constexpr int kCallers = 4;
        constexpr int kRounds = 300;
        std::atomic<int> failures{0};
        std::vector<std::thread> callers;
        for (int caller = 0; caller < kCallers; ++caller)
        {
            callers.emplace_back([&pool, &failures, caller]
            {
                std::vector<int64_t> items(257 + caller * 31);
                for (int round = 0; round < kRounds; ++round)
                {
                    auto add = [](int64_t& value) noexcept { ++value; };
                    pool.ForEach(std::span<int64_t>(items), add);
                    // 돌아온 순간 모든 원소가 이번 회차까지 더해져 있어야 한다(먼저 돌아오면 여기서 걸린다).
                    if (!std::ranges::all_of(items, [round](const int64_t value) { return value == round + 1; }))
                    {
                        failures.fetch_add(1);
                    }
                }
            });
        }
        for (auto& thread : callers)
        {
            thread.join();
        }
        EXPECT_EQ(failures.load(), 0);
    }

    TEST(WorkerPoolTest, WorkersShareTheLoad)
    {
        WorkerPool pool(3);
        pool.Start("TestPool");
        std::mutex mutex;
        std::set<std::thread::id> seen;
        std::vector<int> items(64);
        // 원소마다 잠깐 머물러 부른 스레드 혼자 조각을 다 가져가지 못하게 한다.
        auto record = [&](int&) noexcept
        {
            {
                const std::lock_guard lock(mutex);
                seen.insert(std::this_thread::get_id());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
        pool.ForEach(std::span<int>(items), record);
        EXPECT_GE(seen.size(), 2u);
    }

    TEST(WorkerPoolTest, StopWithoutStartAndRestart)
    {
        WorkerPool pool(2);
        pool.Stop();
        pool.Start("TestPool");
        ExpectEachVisitedOnce(pool, 100);
        pool.Stop();
        pool.Start("TestPool");
        ExpectEachVisitedOnce(pool, 100);
    }
}
