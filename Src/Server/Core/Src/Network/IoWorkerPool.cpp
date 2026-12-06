#include "pch.h"
#include "Server/Core/Src/Network/IoWorkerPool.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    IoWorkerPool::IoWorkerPool(const size_t size)
    {
        if (size == 0)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                      "IoWorkerPool: size는 0보다 커야 한다");
        }

        // 소켓을 만드는 쪽(Listener/Connector)보다 이 풀이 먼저 생기므로 여기서 초기화한다.
        InitWinsock();

        _workers.reserve(size);
        for (size_t i = 0; i < size; ++i)
        {
            _workers.push_back(std::make_unique<IoWorker>(i));
        }
    }

    IoWorkerPool::~IoWorkerPool()
    {
        Stop();
        Join();
    }

    void IoWorkerPool::Start()
    {
        for (const auto& worker : _workers)
        {
            worker->Start();
        }
    }

    void IoWorkerPool::Stop()
    {
        for (const auto& worker : _workers)
        {
            worker->Stop();
        }
    }

    void IoWorkerPool::Join()
    {
        for (const auto& worker : _workers)
        {
            worker->Join();
        }
    }

    IoWorker& IoWorkerPool::Next() noexcept
    {
        const auto index = _roundRobinIndex.fetch_add(1, std::memory_order_relaxed) % _workers.size();
        return *_workers[index];
    }

    IoWorker& IoWorkerPool::At(const size_t index) noexcept
    {
        return *_workers[index % _workers.size()];
    }
}
