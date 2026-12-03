#pragma once

#include "Server/Core/Src/Network/IoWorker.h"

namespace Core
{
    // I/O 워커(완료 포트 + 스레드) N개. Next() 를 부르면 라운드로빈으로 하나를 고른다 -- 새 세션을
    // 여러 워커에 고르게 퍼뜨리는 데 쓴다.
    class IoWorkerPool
    {
    public:
        explicit IoWorkerPool(const size_t size);
        ~IoWorkerPool();

        IoWorkerPool(const IoWorkerPool&) = delete;
        IoWorkerPool& operator=(const IoWorkerPool&) = delete;

        void Start();
        void Stop();
        void Join();

        [[nodiscard]] IoWorker& Next() noexcept;
        [[nodiscard]] IoWorker& At(const size_t index) noexcept;
        [[nodiscard]] size_t Size() const noexcept { return _workers.size(); }

    private:
        std::vector<std::unique_ptr<IoWorker>> _workers;
        std::atomic<size_t> _roundRobinIndex{0};
    };
}
