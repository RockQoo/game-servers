#pragma once

namespace Core
{
    // 스레드마다 다른 칸(캐시 라인)에 더하고 읽을 때 합친다: 계수기 하나를 모든 스레드가 더하면 캐시 라인이 오가며 계측이 처리량을 바꾼다.
    // 끝난 스레드의 칸은 돌려받는다(번호를 계속 늘리면 짧은 스레드풀 스레드가 지나간 뒤 새 스레드가 레인과 같은 칸을 받는다).
    // 살아 있는 스레드가 kStripes 보다 많을 때만 넘친 스레드가 id 해시로 칸을 같이 쓴다(값은 맞고 줄만 다툰다).
    // 읽기(Read·Take)는 지표 스레드 하나가 부른다.
    namespace StripeDetail
    {
        inline constexpr size_t kStripes = 64;
        static_assert(kStripes == std::numeric_limits<uint64_t>::digits, "쓰는 칸 표시를 uint64_t 비트 하나씩으로 든다");

        // 상수 초기화·소멸자 없음이라 프로세스 종료 중에 늦게 끝나는 스레드가 돌려줘도 안전하다.
        [[nodiscard]] inline std::atomic<uint64_t>& UsedStripes() noexcept
        {
            static std::atomic<uint64_t> s_used{0};
            return s_used;
        }

        // 다 찼으면 kStripes.
        [[nodiscard]] inline size_t AcquireStripe() noexcept
        {
            auto& used = UsedStripes();
            uint64_t current = used.load(std::memory_order_relaxed);
            for (;;)
            {
                if (current == ~uint64_t{0})
                {
                    return kStripes;
                }
                const auto index = static_cast<size_t>(std::countr_one(current));
                if (used.compare_exchange_weak(current, current | (uint64_t{1} << index), std::memory_order_relaxed))
                {
                    return index;
                }
            }
        }

        struct ThreadStripe final
        {
            ThreadStripe() noexcept
                : owned(AcquireStripe())
                , index(owned < kStripes ? owned : std::hash<std::thread::id>{}(std::this_thread::get_id()) % kStripes)
            {
            }

            ~ThreadStripe()
            {
                if (owned < kStripes)
                {
                    UsedStripes().fetch_and(~(uint64_t{1} << owned), std::memory_order_relaxed);
                }
            }

            ThreadStripe(const ThreadStripe&) = delete;
            ThreadStripe& operator=(const ThreadStripe&) = delete;
            ThreadStripe(ThreadStripe&&) = delete;
            ThreadStripe& operator=(ThreadStripe&&) = delete;

            // 쥔 칸(넘쳤으면 kStripes)
            size_t owned;
            // 더할 칸
            size_t index;
        };

        [[nodiscard]] inline size_t ThisThreadStripe() noexcept
        {
            thread_local const ThreadStripe t_stripe;
            return t_stripe.index;
        }
    }

    template <size_t N>
    class StripedCounters final
    {
    public:
        using Values = std::array<uint64_t, N>;

        StripedCounters() = default;
        StripedCounters(const StripedCounters&) = delete;
        StripedCounters& operator=(const StripedCounters&) = delete;

        // 레인·io 스레드 전에 한 번. 도중에 바꿔도 깨지지 않고 몇 번이 빠지거나 더해질 뿐이다.
        void SetEnabled(const bool isEnabled) noexcept { _isEnabled.store(isEnabled, std::memory_order_relaxed); }
        [[nodiscard]] bool IsEnabled() const noexcept { return _isEnabled.load(std::memory_order_relaxed); }

        void Add(const size_t index, const uint64_t count = 1) noexcept
        {
            if (!_isEnabled.load(std::memory_order_relaxed))
            {
                return;
            }
            _stripes[StripeDetail::ThisThreadStripe()].values[index].fetch_add(count, std::memory_order_relaxed);
        }

        // 비우지 않으므로 읽는 곳이 여럿이어도 서로 구간을 빼앗지 않는다.
        [[nodiscard]] Values Read() const noexcept
        {
            Values values{};
            for (const auto& stripe : _stripes)
            {
                for (size_t index = 0; index < N; ++index)
                {
                    values[index] += stripe.values[index].load(std::memory_order_relaxed);
                }
            }
            return values;
        }

        // 읽는 쪽이 하나일 때만 쓴다(Read 와 섞지 않는다).
        [[nodiscard]] Values Take() noexcept
        {
            Values values{};
            for (auto& stripe : _stripes)
            {
                for (size_t index = 0; index < N; ++index)
                {
                    values[index] += stripe.values[index].exchange(0, std::memory_order_relaxed);
                }
            }
            return values;
        }

    private:
        // C4324(맞춤 때문에 채움)는 의도한 결과다 -- 칸마다 캐시 라인을 띄운다.
#pragma warning(push)
#pragma warning(disable : 4324)
        struct alignas(std::hardware_destructive_interference_size) Stripe
        {
            std::array<std::atomic<uint64_t>, N> values{};
        };
#pragma warning(pop)

        std::atomic<bool> _isEnabled{false};
        std::array<Stripe, StripeDetail::kStripes> _stripes{};
    };
}
