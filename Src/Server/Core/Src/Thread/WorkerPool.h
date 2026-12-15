#pragma once

namespace Core
{
    // 고정 크기 fork-join 풀: ForEach 를 부른 스레드도 같이 돌고, 다 끝나야 돌아온다. 여러 스레드가 동시에 불러도 된다.
    // std::execution::par 대신 쓰는 이유: 워커 수를 정할 수 없다(OS 기본 스레드풀, 코어 수만큼). 워커를 설정 수로 묶으니 같은
    // 틱에 CPU 가 더 적었다(자세히: Docs/thread-tuning.html). 워커는 일이 없으면 condition_variable 로 잠든다(spin 없음).
    class WorkerPool final
    {
    public:
        using UPtr = std::unique_ptr<WorkerPool>;

        // 0 이면 스레드를 만들지 않고 ForEach 가 부른 스레드에서 차례로 돈다.
        explicit WorkerPool(size_t threadCount);
        ~WorkerPool();

        WorkerPool(const WorkerPool&) = delete;
        WorkerPool& operator=(const WorkerPool&) = delete;

        void Start(const std::string& name);

        // 전제: ForEach 를 부르는 쪽이 다 멈춘 뒤. 그 전에 불러도 ForEach 는 남은 몫을 부른 스레드가 마저 돌아 끝난다.
        void Stop();

        [[nodiscard]] size_t ThreadCount() const noexcept { return _threadCount; }

        // func 는 예외를 던지면 안 된다(워커 스레드에서 새면 std::terminate) -- noexcept 로 받는다.
        template <typename T, typename TFunc>
        void ForEach(const std::span<T> items, TFunc& func)
        {
            static_assert(std::is_nothrow_invocable_v<TFunc&, T&>, "ForEach 의 func 는 noexcept 여야 한다");

            struct Context
            {
                std::span<T> items;
                TFunc* func;
            };
            Context context{items, &func};
            Run(items.size(), &context, [](void* raw, const size_t begin, const size_t end) noexcept
            {
                auto& ctx = *static_cast<Context*>(raw);
                for (size_t index = begin; index < end; ++index)
                {
                    (*ctx.func)(ctx.items[index]);
                }
            });
        }

    private:
        using RangeFn = void (*)(void* context, size_t begin, size_t end) noexcept;

        // 부른 스레드의 스택에 산다: 큐에서 빠지고 붙은 워커가 0 이 될 때까지 Run 이 돌아오지 않아 매달리지 않는다.
        struct Job
        {
            RangeFn fn{};
            void* context{};
            size_t count{};
            size_t chunk{};
            std::atomic<size_t> next{0};
            // _mutex 로 지킨다
            size_t workers{0};
            std::condition_variable left;
        };

        void Run(size_t count, void* context, RangeFn fn);
        static void RunChunks(Job& job) noexcept;
        void WorkerLoop();
        void RemoveJobLocked(const Job& job);

        const size_t _threadCount;
        std::vector<std::thread> _threads;

        std::mutex _mutex;
        std::condition_variable _ready;
        std::deque<Job*> _jobs;
        bool _isStopping{false};
    };
}
