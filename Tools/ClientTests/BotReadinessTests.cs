using StressBot;

namespace ClientTests;

// --home-zone 입장으로 도착을 세우는 것은 wander 만이다. gather·handoff 에 --home-zone 을 줘도 원·첫 목표에 닿기 전에는 준비가 아니다
// (전에는 --mode=gather --home-zone=1 이면 첫 입장에서 준비가 끝나 원에 닿기 전에 측정이 시작됐다).
[TestClass]
public sealed class BotReadinessTests
{
    [TestMethod]
    [DataRow("gather", 1u, 1u, false)]
    [DataRow("handoff", 1u, 1u, false)]
    [DataRow("wander", 5u, 5u, true)]
    [DataRow("wander", 5u, 1u, false)]
    [DataRow("wander", 0u, 1u, false)]
    [DataRow("login", 1u, 1u, false)]
    public void OnlyWanderWithHomeZoneArrivesByEnteringThatZone(string mode, uint homeZone, uint enteredZone, bool expected)
    {
        Assert.AreEqual(expected, BotReadiness.EnterMarksArrival(mode, homeZone, enteredZone));
    }

    [TestMethod]
    [DataRow("gather", 1u, false, false)]    // 홈 존에 들어왔어도 원에 닿기 전
    [DataRow("gather", 1u, true, true)]
    [DataRow("handoff", 1u, false, false)]   // 첫 목표 도착 전
    [DataRow("handoff", 0u, true, true)]
    [DataRow("wander", 5u, false, false)]    // 학살 숲 입장 전
    [DataRow("wander", 5u, true, true)]
    [DataRow("wander", 0u, false, true)]     // --home-zone 없으면 입장만으로
    [DataRow("login", 0u, false, true)]
    public void EnteredBotIsReadyWhenItNeedsNoArrivalOrHasArrived(string mode, uint homeZone, bool arrived, bool expected)
    {
        Assert.AreEqual(expected, BotReadiness.IsReady(mode, homeZone, entered: true, idle: false, arrived));
    }

    [TestMethod]
    public void NotEnteredIsNeverReadyAndIdleIsReadyOnceEntered()
    {
        Assert.IsFalse(BotReadiness.IsReady("wander", 0, entered: false, idle: true, arrived: true));
        Assert.IsTrue(BotReadiness.IsReady("gather", 1, entered: true, idle: true, arrived: false));
    }
}
