using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 부하 봇 측정 모드의 지연 집계(<see cref="LatencyStats"/>)와 채팅에 싣는 보낸 시각(<see cref="LatencyStamp"/>).
/// 백분위는 가장 가까운 순위 표본이 든 히스토그램 칸의 위쪽 경계(오차 0.8% 이하, 최대보다 크지 않다)라 손으로 셈한 값 이상, 1% 안으로 맞춘다.
/// 평균·최대·개수는 그대로 맞춘다.
/// </summary>
[TestClass]
public sealed class LatencyStatsTests
{
    private static void AssertNear(double exact, double actual, string what)
    {
        Assert.IsTrue(actual >= exact && actual <= exact * 1.01, $"{what} {actual} 은 {exact} 이상, 1% 안이어야 한다");
    }

    [TestMethod]
    public void EmptyIsAllZero()
    {
        var stats = new LatencyStats();
        Assert.AreEqual(LatencyStats.Summary.Empty, stats.Take());
        Assert.AreEqual(LatencyStats.Summary.Empty, stats.Total());
    }

    [TestMethod]
    public void HundredSamplesGiveNearestRankPercentiles()
    {
        // 1..100 을 섞어 넣는다. P50 = 50번째 = 50, P99 = 99번째 = 99, 최대 100, 평균 50.5.
        var stats = new LatencyStats();
        foreach (var value in Enumerable.Range(1, 100).OrderBy(v => (v * 37) % 101))
        {
            stats.Add(value);
        }

        var summary = stats.Take();
        Assert.AreEqual(100, summary.Count);
        AssertNear(50.0, summary.P50Ms, "P50");
        AssertNear(99.0, summary.P99Ms, "P99");
        Assert.AreEqual(100.0, summary.MaxMs);
        Assert.AreEqual(50.5, summary.AvgMs, 1e-9);
    }

    [TestMethod]
    public void SmallSampleP99IsTheMax()
    {
        // 정확한 기준값(정렬한 표본). n = 10 이면 ceil(0.99 x 10) = 10번째 = 최대. ceil(0.5 x 10) = 5번째.
        var sorted = Enumerable.Range(1, 10).Select(v => v * 10.0).ToList();
        Assert.AreEqual(100.0, LatencyStats.Percentile(sorted, 0.99));
        Assert.AreEqual(50.0, LatencyStats.Percentile(sorted, 0.50));
        Assert.AreEqual(7.0, LatencyStats.Percentile([7.0], 0.50));

        // 히스토그램도 n = 10 의 P99 는 최대다(최대보다 크게 말하지 않는다).
        var stats = new LatencyStats();
        sorted.ForEach(stats.Add);
        Assert.AreEqual(100.0, stats.Take().P99Ms);
    }

    /// <summary>칸 경계: 128us 미만은 1us 칸, 그 위는 칸 폭이 값의 1/128 이하이고 위쪽 경계가 값 이상이다.</summary>
    [TestMethod]
    public void BucketsAreExactBelow128usAndWithinOneOver128Above()
    {
        for (long us = 0; us < LatencyStats.SubBucketCount; us++)
        {
            Assert.AreEqual(us, LatencyStats.UpperBoundOf(LatencyStats.BucketOf(us)));
        }

        foreach (var us in new long[] { 128, 129, 255, 256, 1_000, 49_999, 50_000, 99_000, 1_000_000, 3_600_000_000, (1L << 36) - 1 })
        {
            var upper = LatencyStats.UpperBoundOf(LatencyStats.BucketOf(us));
            Assert.IsTrue(upper >= us && upper - us <= us / 128, $"{us}us -> {upper}us");
        }

        Assert.AreEqual(LatencyStats.BucketCount - 1, LatencyStats.BucketOf(long.MaxValue));
        Assert.AreEqual(0, LatencyStats.BucketOf(-5));
    }

    [TestMethod]
    public void TakeEmptiesTheWindowButTotalKeepsEverything()
    {
        var stats = new LatencyStats();
        stats.Add(5);
        stats.Add(15);
        Assert.AreEqual(2, stats.Take().Count);

        stats.Add(25);
        var second = stats.Take();
        Assert.AreEqual(1, second.Count);
        Assert.AreEqual(25.0, second.P50Ms, "표본 하나면 최대(25)보다 크게 말하지 않는다");

        var total = stats.Total();
        Assert.AreEqual(3, total.Count);
        AssertNear(15.0, total.P50Ms, "P50");
        Assert.AreEqual(25.0, total.MaxMs);
    }

    [TestMethod]
    public void ConcurrentAddsAreNotLost()
    {
        var stats = new LatencyStats();
        Parallel.For(0, 8, _ =>
        {
            for (var i = 0; i < 10_000; i++)
            {
                stats.Add(i % 100);
            }
        });

        Assert.AreEqual(80_000, stats.Total().Count);
    }

    /// <summary>
    /// 12-07 2차 리뷰 C1-07 재현: 표본을 아무리 많이 넣어도 메모리가 늘지 않는다(고정 크기 히스토그램). 수정 전에는 표본을 두 List(구간·전체)에
    /// 모두 담아 200만 개면 수십 MB 를 할당했다(gather 300봇 x 300초면 표본 약 1,350만 개).
    /// </summary>
    [TestMethod]
    public void ManySamplesDoNotGrowMemory()
    {
        var stats = new LatencyStats();
        stats.Add(1.0);   // 처음 한 번에 드는 것(있다면)은 빼고 잰다
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var i = 0; i < 2_000_000; i++)
        {
            stats.Add(i % 500 * 0.1);
        }

        var allocated = GC.GetAllocatedBytesForCurrentThread() - before;
        Assert.IsTrue(allocated < 64 * 1024, $"표본 200만 개를 넣는 데 {allocated} 바이트를 할당했다");
        Assert.AreEqual(2_000_001, stats.Total().Count);
    }

    /// <summary>
    /// C1-07: 히스토그램으로 낸 P50·P99 가 정렬한 실제 표본의 가장 가까운 순위 값과 상대 오차 1% 안이고 그 값보다 작지 않다(칸의 위쪽 경계,
    /// 최대보다 크게 말하지 않는다). 평균·최대·개수는 1us 단위로 정확하다. 실제 지연 모양(대부분 몇 ms, 드물게 수백 ms)을 섞는다.
    /// </summary>
    [TestMethod]
    public void HistogramPercentilesStayWithinOnePercentOfExact()
    {
        var random = new Random(12345);
        var stats = new LatencyStats();
        var samples = new List<double>();
        for (var i = 0; i < 200_000; i++)
        {
            var ms = random.NextDouble() < 0.98 ? 0.5 + random.NextDouble() * 10 : 50 + random.NextDouble() * 900;
            ms = Math.Round(ms, 3);   // 1us 단위(히스토그램이 1us 로 센다)
            samples.Add(ms);
            stats.Add(ms);
        }

        samples.Sort();
        var exactP50 = LatencyStats.Percentile(samples, 0.50);
        var exactP99 = LatencyStats.Percentile(samples, 0.99);
        foreach (var summary in new[] { stats.Total(), stats.Take() })
        {
            Assert.AreEqual(samples.Count, summary.Count);
            Assert.AreEqual(samples.Average(), summary.AvgMs, 1e-6);
            Assert.AreEqual(samples[^1], summary.MaxMs, 1e-9);
            Assert.IsTrue(summary.P50Ms >= exactP50 && summary.P50Ms <= exactP50 * 1.01, $"P50 {summary.P50Ms} vs {exactP50}");
            Assert.IsTrue(summary.P99Ms >= exactP99 && summary.P99Ms <= exactP99 * 1.01, $"P99 {summary.P99Ms} vs {exactP99}");
        }
    }

    [TestMethod]
    public void StampRoundTripsAndOtherChatIsIgnored()
    {
        var text = LatencyStamp.Make(1234567890123);
        Assert.IsTrue(LatencyStamp.TryRead(text, out var stamp));
        Assert.AreEqual(1234567890123, stamp);
        Assert.IsTrue(System.Text.Encoding.UTF8.GetByteCount(text) <= Packets.MaxChatBytes);

        Assert.IsFalse(LatencyStamp.TryRead("sb1 부하 테스트 중", out _));
        Assert.IsFalse(LatencyStamp.TryRead("t:", out _));
        Assert.IsFalse(LatencyStamp.TryRead("t:-5", out _));
        Assert.IsFalse(LatencyStamp.TryRead("t:12x", out _));
    }

    [TestMethod]
    public void ElapsedUsesStopwatchFrequency()
    {
        var frequency = System.Diagnostics.Stopwatch.Frequency;
        Assert.AreEqual(1000.0, LatencyStamp.ElapsedMs(0, frequency), 1e-9);
        Assert.AreEqual(250.0, LatencyStamp.ElapsedMs(frequency, frequency + frequency / 4), 1e-6);
    }
}
