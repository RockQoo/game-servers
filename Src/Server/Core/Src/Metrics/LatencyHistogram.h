#pragma once

namespace Core
{
    // 걸린 시간의 분포. 어느 스레드에서 Record 해도 된다.
    // 칸: 16ns 미만은 값 그대로, 그 위는 2배 구간마다 16칸(칸 폭 ≤ 값의 1/16 → 오차 6.25% 이하), 2^36ns 넘는 값은 마지막 칸.
    // 분위수는 그 순위가 든 칸의 위쪽 경계 값("p99 는 이 값 이하")이고 max 를 넘지 않는다.

    // 시간은 모두 ns.
    struct HistogramSnapshot final
    {
        int64_t count{};
        int64_t sum{};
        int64_t p50{};
        int64_t p90{};
        int64_t p99{};
        int64_t p999{};
        int64_t max{};
    };

    class LatencyHistogram final
    {
    public:
        static constexpr int32_t kSubBucketBits = 4;
        static constexpr int32_t kSubBucketCount = 1 << kSubBucketBits;
        // 2^36ns ≈ 68.7초
        static constexpr int32_t kMaxBits = 36;
        static constexpr size_t kBucketCount = static_cast<size_t>(kMaxBits - kSubBucketBits + 1) * kSubBucketCount;

        LatencyHistogram() = default;
        ~LatencyHistogram() = default;
        LatencyHistogram(const LatencyHistogram&) = delete;
        LatencyHistogram& operator=(const LatencyHistogram&) = delete;
        LatencyHistogram(LatencyHistogram&&) = delete;
        LatencyHistogram& operator=(LatencyHistogram&&) = delete;

        void Record(std::chrono::nanoseconds elapsed) noexcept;

        [[nodiscard]] HistogramSnapshot Snapshot() const noexcept;

        // 읽는 쪽은 한 스레드만. 칸마다 exchange 라 값을 잃지 않지만, 경계에 걸린 값 하나는 개수·합·max 가
        // 서로 다른 구간에 갈 수 있다(수 초 구간이면 무시할 만하다).
        HistogramSnapshot SnapshotAndReset() noexcept;

        // 테스트용으로 공개한다.
        [[nodiscard]] static size_t BucketOf(uint64_t nanoseconds) noexcept;
        [[nodiscard]] static int64_t UpperBoundOf(size_t bucket) noexcept;

    private:
        std::array<std::atomic<int64_t>, kBucketCount> _buckets{};
        std::atomic<int64_t> _sum{};
        std::atomic<int64_t> _max{};
    };
}
