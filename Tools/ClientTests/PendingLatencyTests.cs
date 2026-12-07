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

    /// <summary>
    /// 재현(12-07 4차 리뷰 C1-03): 넘기 A 를 덮어쓴 넘기 B 가 기다리는 중에, B 를 보내기 전에 받은 A 의 늦은 입장 통지가 처리되면
    /// B 의 응답으로 잡혀 지연이 음수(LatencyStats 에서는 0)로 나왔다. 보낸 시각보다 먼저 받은 응답은 이 요청의 것이 아니다.
    /// </summary>
    [TestMethod]
    public void ResponseReceivedBeforeTheRequestWasSentIsNotItsResponse()
    {
        var pending = new PendingLatency(Ms(60_000));
        pending.Start(Ms(1000));
        pending.Start(Ms(2000));
        Assert.IsNull(pending.Complete(Ms(1500)), "B 를 보내기 전에 받은 A 의 응답이 B 의 지연으로 잡혔다");
        Assert.IsTrue(pending.Pending, "B 는 계속 기다린다");
        Assert.AreEqual(80.0, pending.Complete(Ms(2080))!.Value, 0.01);
    }

    /// <summary>표(handoff = 들어갈 존 id)가 다른 응답은 기다리는 요청의 것이 아니다 -- 버리고 계속 기다린다(12-07 4차 리뷰 C1-03).</summary>
    [TestMethod]
    public void ResponseWithAnotherTagIsNotItsResponse()
    {
        var pending = new PendingLatency(Ms(60_000));
        pending.Start(Ms(1000), tag: 2);
        pending.Start(Ms(2000), tag: 1);
        Assert.IsNull(pending.Complete(Ms(2010), tag: 2), "앞 요청(존 2)의 늦은 응답이 존 1 요청의 지연으로 잡혔다");
        Assert.AreEqual(50.0, pending.Complete(Ms(2050), tag: 1)!.Value, 0.01);
        Assert.AreEqual(1, pending.Lost);
    }
}
