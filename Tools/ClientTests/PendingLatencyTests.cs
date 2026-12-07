using System.Diagnostics;
using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 응답을 기다리는 요청 하나의 지연(<see cref="PendingLatency"/>, 부하 봇 handoff, 12-07 리뷰 C1-10).
/// 수정 전 봇은 "기다리는 것이 없을 때만 찍고 응답에만 비우는" 모양이라, 응답 없이 남은 시각이 다음 존 이동을 몇 초씩 부풀렸다.
/// </summary>
[TestClass]
public sealed class PendingLatencyTests
{
    private static long Ms(double ms) => (long)(ms * Stopwatch.Frequency / 1000.0);

    [TestMethod]
    public void ResponseGivesTheElapsedTimeAndClears()
    {
        var pending = new PendingLatency(Ms(5000));
        pending.Start(Ms(1000));
        Assert.IsTrue(pending.Pending);
        Assert.AreEqual(120.0, pending.Complete(Ms(1120))!.Value, 0.01);
        Assert.IsFalse(pending.Pending);
        Assert.IsNull(pending.Complete(Ms(2000)), "기다리던 것이 없으면 응답을 세지 않는다");
        Assert.AreEqual(0, pending.Lost);
    }

    /// <summary>재현: 경계를 넘었는데 입장 통지가 없고 10초 뒤 다시 넘었다 -- 다음 통지는 새로 넘은 때부터 잰다(수정 전 = 10100ms).</summary>
    [TestMethod]
    public void NewRequestReplacesAnUnansweredOneAndCountsItAsLost()
    {
        var pending = new PendingLatency(Ms(60_000));
        pending.Start(Ms(1000));
        pending.Start(Ms(11_000));
        Assert.AreEqual(100.0, pending.Complete(Ms(11_100))!.Value, 0.01);
        Assert.AreEqual(1, pending.Lost);
    }

    [TestMethod]
    public void RequestOlderThanTheTimeoutIsDroppedAsLost()
    {
        var pending = new PendingLatency(Ms(5000));
        pending.Start(Ms(1000));
        Assert.IsFalse(pending.Expire(Ms(5999)), "시한 전에는 버리지 않는다");
        Assert.IsTrue(pending.Expire(Ms(6000)));
        Assert.IsFalse(pending.Pending);
        Assert.AreEqual(1, pending.Lost);
        Assert.IsNull(pending.Complete(Ms(6100)), "버린 요청의 늦은 응답은 지연으로 세지 않는다");
        Assert.IsFalse(pending.Expire(Ms(99_000)), "기다리는 것이 없으면 아무 일 없다");
    }
}
