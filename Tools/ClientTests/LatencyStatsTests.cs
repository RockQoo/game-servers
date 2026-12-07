using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 부하 봇 측정 모드의 지연 집계(<see cref="LatencyStats"/>)와 채팅에 싣는 보낸 시각(<see cref="LatencyStamp"/>).
/// 백분위는 가장 가까운 순위(보간 없음)라 손으로 셈한 값과 그대로 맞춘다.
/// </summary>
[TestClass]
public sealed class LatencyStatsTests
{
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
        Assert.AreEqual(50.0, summary.P50Ms);
        Assert.AreEqual(99.0, summary.P99Ms);
        Assert.AreEqual(100.0, summary.MaxMs);
        Assert.AreEqual(50.5, summary.AvgMs, 1e-9);
    }

    [TestMethod]
    public void SmallSampleP99IsTheMax()
    {
        // n = 10 이면 ceil(0.99 x 10) = 10번째 = 최대. ceil(0.5 x 10) = 5번째.
        var sorted = Enumerable.Range(1, 10).Select(v => v * 10.0).ToList();
        Assert.AreEqual(100.0, LatencyStats.Percentile(sorted, 0.99));
        Assert.AreEqual(50.0, LatencyStats.Percentile(sorted, 0.50));
        Assert.AreEqual(7.0, LatencyStats.Percentile([7.0], 0.50));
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
        Assert.AreEqual(25.0, second.P50Ms);

        var total = stats.Total();
        Assert.AreEqual(3, total.Count);
        Assert.AreEqual(15.0, total.P50Ms);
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
