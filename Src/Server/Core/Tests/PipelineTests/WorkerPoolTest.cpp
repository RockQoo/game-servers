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
        std::vector<std::atomic<int32_t>> visits(count);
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
        for (const size_t count : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, size_t{19}, size_t{20}, size_t{21},
                                   size_t{1000}, size_t{4097}})
        {
            ExpectEachVisitedOnce(pool, count);
        }
    }

    TEST(WorkerPoolTest, ZeroThreadsRunsOnTheCallingThread)
    {
        WorkerPool pool(0);
        pool.Start("TestPool");
        const auto caller = std::this_thread::get_id();
        std::vector<int32_t> items(100);
        bool isOtherThread = false;
        auto check = [&](int32_t&) noexcept { isOtherThread = isOtherThread || std::this_thread::get_id() != caller; };
        pool.ForEach(std::span<int32_t>(items), check);
        EXPECT_FALSE(isOtherThread);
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
        constexpr int32_t kCallers = 4;
        constexpr int32_t kRounds = 300;
        std::atomic<int32_t> failures{0};
        std::vector<std::thread> callers;
        for (int32_t caller = 0; caller < kCallers; ++caller)
        {
            callers.emplace_back([&pool, &failures, caller]
            {
                std::vector<int64_t> items(257 + caller * 31);
                for (int32_t round = 0; round < kRounds; ++round)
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
        std::set<std::thread::id> seenThreadIds;
        std::vector<int32_t> items(64);
        // 원소마다 잠깐 머물러 부른 스레드 혼자 조각을 다 가져가지 못하게 한다.
        auto record = [&](int32_t&) noexcept
        {
            {
                const std::lock_guard lock(mutex);
                seenThreadIds.insert(std::this_thread::get_id());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        };
        pool.ForEach(std::span<int32_t>(items), record);
        EXPECT_GE(seenThreadIds.size(), 2u);
    }

    // 헤더가 약속하는 Stop 앞당김: 도는 중인 ForEach 가 서지 않고 원소마다 한 번씩 마저 돈다. 호출자 둘이 같이 돌 때도.
    TEST(WorkerPoolTest, StopDuringForEachStillFinishesEachItemOnce)
    {
        constexpr int32_t kCallers = 2;
        constexpr size_t kItems = 200;
        WorkerPool pool(3);
        pool.Start("TestPool");

        std::atomic<int32_t> started{0};
        std::atomic<int32_t> finished{0};
        std::vector<std::vector<std::atomic<int32_t>>> visits(kCallers);
        std::vector<std::thread> callers;
        for (int32_t caller = 0; caller < kCallers; ++caller)
        {
            visits[caller] = std::vector<std::atomic<int32_t>>(kItems);
            callers.emplace_back([&, caller]
            {
                std::vector<size_t> indices(kItems);
                std::iota(indices.begin(), indices.end(), size_t{0});
                auto visit = [&](const size_t& index) noexcept
                {
                    if (visits[caller][index].fetch_add(1) == 0 && index == 0)
                    {
                        started.fetch_add(1);
                    }
                    // sleep 은 Windows 에서 ms 단위로 늘어져 바쁜 대기로 원소마다 잠깐 머문다(Stop 이 도는 중에 걸리게).
                    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(20);
                    while (std::chrono::steady_clock::now() < until) {}
                };
                pool.ForEach(std::span<size_t>(indices), visit);
                finished.fetch_add(1);
            });
        }

        while (started.load() < kCallers)
        {
            std::this_thread::yield();
        }
        pool.Stop();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (finished.load() < kCallers && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
        }
        EXPECT_EQ(finished.load(), kCallers) << "Stop 뒤 ForEach 가 돌아오지 않음";
        for (auto& thread : callers)
        {
            thread.join();
        }
        for (int32_t caller = 0; caller < kCallers; ++caller)
        {
            for (size_t index = 0; index < kItems; ++index)
            {
                ASSERT_EQ(visits[caller][index].load(), 1) << "caller " << caller << " index " << index;
            }
        }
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
