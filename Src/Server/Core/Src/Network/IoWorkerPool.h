#pragma once

#include "Server/Core/Src/Network/IoWorker.h"

namespace Core
{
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

    private:
        std::vector<std::unique_ptr<IoWorker>> _workers;
        std::atomic<size_t> _roundRobinIndex{0};
    };
}
