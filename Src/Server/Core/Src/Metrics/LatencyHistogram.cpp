#include "pch.h"
#include "Server/Core/Src/Metrics/LatencyHistogram.h"

namespace Core
{
    namespace
    {
        using Counts = std::array<int64_t, LatencyHistogram::kBucketCount>;

        constexpr int32_t kP50Permille = 500;
        constexpr int32_t kP90Permille = 900;
        constexpr int32_t kP99Permille = 990;
        constexpr int32_t kP999Permille = 999;

        int64_t Percentile(const Counts& counts, const int64_t total, const int64_t max,
                           const int64_t permille) noexcept
        {
            if (total == 0)
            {
                return 0;
            }
            const auto rank = std::max(int64_t{1}, (total * permille + 999) / 1000);
            int64_t seen = 0;
            for (size_t bucket = 0; bucket < counts.size(); ++bucket)
            {
                seen += counts[bucket];
                if (seen >= rank)
                {
                    // 마지막 칸은 범위를 넘은 값도 받으므로 경계 대신 max 로 말한다
                    return bucket + 1 == counts.size() ? max : std::min(LatencyHistogram::UpperBoundOf(bucket), max);
                }
            }
            return max;
        }

        HistogramSnapshot Summarize(const Counts& counts, const int64_t sum, const int64_t max) noexcept
        {
            HistogramSnapshot snapshot{};
            snapshot.count = std::ranges::fold_left(counts, int64_t{0}, std::plus{});
            snapshot.sum = sum;
            snapshot.max = max;
            snapshot.p50 = Percentile(counts, snapshot.count, max, kP50Permille);
            snapshot.p90 = Percentile(counts, snapshot.count, max, kP90Permille);
            snapshot.p99 = Percentile(counts, snapshot.count, max, kP99Permille);
            snapshot.p999 = Percentile(counts, snapshot.count, max, kP999Permille);
            return snapshot;
        }
    }

    size_t LatencyHistogram::BucketOf(const uint64_t nanoseconds) noexcept
    {
        if (nanoseconds < kSubBucketCount)
        {
            // 16 미만은 값 그대로
            return static_cast<size_t>(nanoseconds);
        }
        // 가장 높은 1 비트 위치(4 이상). 위 5비트(16~31)에서 16 을 빼면 구간 안 칸 번호다.
        const auto top = std::bit_width(nanoseconds) - 1;
        if (top >= kMaxBits)
        {
            return kBucketCount - 1;
        }
        const auto shift = top - kSubBucketBits;
        const auto sub = static_cast<size_t>((nanoseconds >> shift) - kSubBucketCount);
        return static_cast<size_t>(top - kSubBucketBits + 1) * kSubBucketCount + sub;
    }

    int64_t LatencyHistogram::UpperBoundOf(const size_t bucket) noexcept
    {
        if (bucket < kSubBucketCount)
        {
            return static_cast<int64_t>(bucket);
        }
        // 1 이상
        const auto group = static_cast<int32_t>(bucket / kSubBucketCount);
        const auto sub = static_cast<int64_t>(bucket % kSubBucketCount);
        // 칸 폭 = 2^shift
        const auto shift = group - 1;
        const auto lower = (kSubBucketCount + sub) << shift;
        return lower + (int64_t{1} << shift) - 1;
    }

    void LatencyHistogram::Record(const std::chrono::nanoseconds elapsed) noexcept
    {
        const auto value = std::max(int64_t{0}, static_cast<int64_t>(elapsed.count()));
        _buckets[BucketOf(static_cast<uint64_t>(value))].fetch_add(1, std::memory_order_relaxed);
        _sum.fetch_add(value, std::memory_order_relaxed);
        auto current = _max.load(std::memory_order_relaxed);
        while (value > current && !_max.compare_exchange_weak(current, value, std::memory_order_relaxed))
        {
        }
    }

    HistogramSnapshot LatencyHistogram::Snapshot() const noexcept
    {
        Counts counts{};
        for (size_t bucket = 0; bucket < kBucketCount; ++bucket)
        {
            counts[bucket] = _buckets[bucket].load(std::memory_order_relaxed);
        }
        return Summarize(counts, _sum.load(std::memory_order_relaxed), _max.load(std::memory_order_relaxed));
    }

    HistogramSnapshot LatencyHistogram::SnapshotAndReset() noexcept
    {
        Counts counts{};
        for (size_t bucket = 0; bucket < kBucketCount; ++bucket)
        {
            counts[bucket] = _buckets[bucket].exchange(0, std::memory_order_relaxed);
        }
        return Summarize(counts, _sum.exchange(0, std::memory_order_relaxed),
                         _max.exchange(0, std::memory_order_relaxed));
    }
}
