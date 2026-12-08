#include "pch.h"
#include "Server/Core/Src/Thread/WorkerPool.h"

namespace
{
    // 워커 수보다 조각을 많이 내 한 스레드가 늦어도 나머지가 가져간다. 너무 잘게 나누면 조각 가져가기(원자 연산)가 일보다 커진다.
    constexpr size_t kChunksPerThread = 4;
}

namespace Core
{
    WorkerPool::WorkerPool(const size_t threadCount)
        : _threadCount(threadCount)
    {
    }

    WorkerPool::~WorkerPool() { Stop(); }

    void WorkerPool::Start(const std::string& name)
    {
        if (!_threads.empty() || _threadCount == 0)
        {
            return;
        }
        {
            const std::lock_guard lock(_mutex);
            _stopping = false;
        }
        _threads.reserve(_threadCount);
        for (size_t index = 0; index < _threadCount; ++index)
        {
            _threads.emplace_back([this, name, index]
            {
                // 전제: 이름이 ASCII 라 단순 확장으로 충분하다.
                const auto text = name + "#" + std::to_string(index);
                const std::wstring wide(text.begin(), text.end());
                ::SetThreadDescription(::GetCurrentThread(), wide.c_str());
                WorkerLoop();
            });
        }
    }

    void WorkerPool::Stop()
    {
        {
            const std::lock_guard lock(_mutex);
            _stopping = true;
        }
        _ready.notify_all();
        for (auto& thread : _threads)
        {
            if (thread.joinable())
            {
                thread.join();
            }
        }
        _threads.clear();
    }

    void WorkerPool::Run(const size_t count, void* const context, const RangeFn fn)
    {
        if (count == 0)
        {
            return;
        }

        // Start 전이면 붙을 워커가 없어 부른 스레드가 조각을 다 돌고 바로 돌아온다(기다릴 워커 0).
        bool stopping = false;
        {
            const std::lock_guard lock(_mutex);
            stopping = _stopping;
        }
        if (_threadCount == 0 || stopping || count == 1)
        {
            fn(context, 0, count);
            return;
        }

        Job job;
        job.fn = fn;
        job.context = context;
        job.count = count;
        const size_t chunks = (_threadCount + 1) * kChunksPerThread;
        job.chunk = std::max<size_t>(1, (count + chunks - 1) / chunks);

        {
            const std::lock_guard lock(_mutex);
            _jobs.push_back(&job);
        }
        _ready.notify_all();

        RunChunks(job);

        // 큐에서 먼저 빼야 새 워커가 붙지 않는다. 조각은 다 나갔으니 붙어 있던 워커가 모두 떠나면 일이 끝난 것이다.
        std::unique_lock lock(_mutex);
        RemoveJobLocked(job);
        job.left.wait(lock, [&job] { return job.workers == 0; });
    }

    void WorkerPool::RunChunks(Job& job) noexcept
    {
        for (;;)
        {
            const size_t begin = job.next.fetch_add(job.chunk, std::memory_order_relaxed);
            if (begin >= job.count)
            {
                return;
            }
            job.fn(job.context, begin, std::min(begin + job.chunk, job.count));
        }
    }

    void WorkerPool::WorkerLoop()
    {
        std::unique_lock lock(_mutex);
        for (;;)
        {
            _ready.wait(lock, [this] { return _stopping || !_jobs.empty(); });
            if (_jobs.empty())
            {
                return;
            }

            Job& job = *_jobs.front();
            ++job.workers;
            lock.unlock();
            RunChunks(job);
            lock.lock();

            // 조각이 다 나간 일은 큐에서 뺀다: 남겨 두면 다른 워커가 빈 일을 다시 집으며 돈다.
            RemoveJobLocked(job);
            // 잠금을 쥔 채 깨운다: 부른 쪽은 이 잠금을 다시 얻어야 돌아가 job 을 없애므로 깨운 뒤 job 을 만지지 않으면 안전하다.
            if (--job.workers == 0)
            {
                job.left.notify_one();
            }
        }
    }

    void WorkerPool::RemoveJobLocked(const Job& job)
    {
        std::erase(_jobs, &job);
    }
}
