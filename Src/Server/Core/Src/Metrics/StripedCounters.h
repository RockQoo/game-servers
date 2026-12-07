#pragma once

namespace Core
{
    // 여러 스레드가 동시에 더하는 계수기 N 개(부하 측정 지표). 스레드마다 다른 칸(stripe)에 더하고 읽을 때 칸을 합친다 --
    // 계수기 하나를 모든 레인·io 스레드가 같이 더하면 그 캐시 라인이 코어 사이를 오가며 재려는 처리량을 계측이 직접 늘린다(12-07 리뷰 C1-04).
    //
    // **꺼짐 비용**: Add 는 켜짐 표시를 relaxed 로 한 번 읽고 분기한다(원자 더하기 없음, 리뷰 C1-03).
    // **켜짐 비용**: 스레드마다 처음 한 번 칸 번호를 받고(thread_local), 그 뒤로는 자기 칸에 원자 더하기 하나(relaxed). 칸 하나가
    // 계수기 N 개를 한 캐시 라인(N <= 8)에 담으므로 한 스레드의 더하기는 자기 줄만 만진다. **살아 있는 스레드끼리는 칸이 겹치지 않는다** --
    // 끝난 스레드의 번호는 돌려받아 다음 스레드에 준다(12-07 2차 리뷰 C1-04: 번호를 계속 늘리면 OS 스레드풀 타이머 콜백 같은 짧은 스레드가
    // 64개 지나간 뒤 새 스레드가 레인·io 스레드와 같은 칸을 받았다). 살아 있는 스레드가 kStripes 보다 많을 때만 넘친 스레드가
    // 스레드 id 해시로 칸을 나눠 쓴다(원자 더하기라 값은 맞고 그 둘만 줄을 다툰다). 칸에 더해 둔 값은 스레드가 끝나도 칸에 남는다(값은 그대로).
    //
    // 읽기(Read·Take)는 지표 스레드 하나가 부른다고 본다. Take 는 칸마다 exchange 로 비우므로 더하기와 겹쳐도 빠지는 값이 없다.
    namespace StripeDetail
    {
        inline constexpr size_t kStripes = 64;
        static_assert(kStripes == 64, "쓰는 칸 표시를 uint64_t 비트 하나씩으로 든다");

        // 살아 있는 스레드가 쥔 칸(비트 하나 = 칸 하나). 상수 초기화·소멸자 없음이라 프로세스가 끝나는 중에 늦게 끝나는 스레드가 돌려줘도 안전하다.
        [[nodiscard]] inline std::atomic<uint64_t>& UsedStripes() noexcept
        {
            static std::atomic<uint64_t> s_used{0};
            return s_used;
        }

        // 비어 있는 가장 낮은 칸을 쥔다. 다 찼으면 kStripes.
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

        // 스레드 하나의 칸. 스레드가 끝날 때(thread_local 소멸) 쥔 칸을 돌려준다.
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

            size_t owned;   // 쥔 칸(넘쳤으면 kStripes)
            size_t index;   // 더할 칸
        };

        // 이 스레드의 칸 번호(처음 부를 때 정한다).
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

        // 서버가 뜰 때 한 번(레인·io 스레드 전). 도중에 바꿔도 깨지지는 않는다(그 사이 몇 번이 빠지거나 더해질 뿐).
        void SetEnabled(const bool enabled) noexcept { _enabled.store(enabled, std::memory_order_relaxed); }
        [[nodiscard]] bool IsEnabled() const noexcept { return _enabled.load(std::memory_order_relaxed); }

        void Add(const size_t index, const uint64_t count = 1) noexcept
        {
            if (!_enabled.load(std::memory_order_relaxed))
            {
                return;
            }
            _stripes[StripeDetail::ThisThreadStripe()].values[index].fetch_add(count, std::memory_order_relaxed);
        }

        // 누적값(칸 합). 비우지 않으므로 읽는 곳이 여럿이어도 서로 구간을 빼앗지 않는다 -- 차이는 읽는 쪽이 앞 값을 들고 낸다.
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

        // 지난번 Take 뒤로 더해진 양을 꺼내고 비운다. 읽는 쪽이 하나일 때만 쓴다(Read 와 섞지 않는다).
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
        // C4324(맞춤 때문에 채움)는 의도한 결과다 -- 칸마다 캐시 라인을 띄운다(MessageProducer::LaneCounter 주석).
#pragma warning(push)
#pragma warning(disable : 4324)
        struct alignas(64) Stripe
        {
            std::array<std::atomic<uint64_t>, N> values{};
        };
#pragma warning(pop)

        std::atomic<bool> _enabled{false};
        std::array<Stripe, StripeDetail::kStripes> _stripes{};
    };
}
