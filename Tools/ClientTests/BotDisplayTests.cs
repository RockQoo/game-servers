using GameClient.Net;

namespace ClientTests;

// 서버 봇 표시: 머리 위 글, 봇 패널 가지 목록(enum 순서 = 트리 우선순위), 패널 대상 고르기, 오프라인 경로 찍기.
[TestClass]
public sealed class BotDisplayTests
{
    [TestMethod]
    public void HeadLineTellsOfflineFromDevBotsAndHumansGetNothing()
    {
        Assert.AreEqual("[오프라인] 사냥 중", BotDisplay.HeadLine(BotKind.Offline, BotState.Hunting));
        Assert.AreEqual("[봇] 쉬는 중", BotDisplay.HeadLine(BotKind.Dev, BotState.Resting));
        Assert.AreEqual("[오프라인]", BotDisplay.HeadLine(BotKind.Offline, BotState.None), "상태를 아직 안 알린 봇");
        Assert.AreEqual(string.Empty, BotDisplay.HeadLine(BotKind.None, BotState.Hunting), "사람은 표시하지 않는다");
    }

    [TestMethod]
    public void PanelListsEveryBranchInPriorityOrderAndLightsOnlyTheCurrentOne()
    {
        var rows = BotDisplay.Branches(BotState.Looting);
        CollectionAssert.AreEqual(
            new[] { BotState.Dead, BotState.Resting, BotState.Looting, BotState.Hunting, BotState.Moving },
            rows.Select(row => row.State).ToArray(), "죽음 → 쉬기 → 줍기 → 사냥 → 이동(BotServer BotBrain 과 같은 순서)");
        Assert.AreEqual(1, rows.Count(row => row.Lit));
        Assert.IsTrue(rows.Single(row => row.Lit).State == BotState.Looting);
        Assert.IsTrue(rows.All(row => row.Name.Length > 0), "가지마다 이름이 있다(enum 을 늘리면 StateName 도)");
        Assert.AreEqual(0, BotDisplay.Branches(BotState.None).Count(row => row.Lit));
    }

    [TestMethod]
    public void PanelTargetIsTheSelectedBotOtherwiseTheNearest()
    {
        var bots = new[] { (10L, 50f, 0f), (20L, 5f, 0f), (30L, 20f, 0f) };
        Assert.AreEqual(20L, BotDisplay.ChooseTarget(null, bots, 0, 0));
        Assert.AreEqual(10L, BotDisplay.ChooseTarget(10, bots, 0, 0), "고른 봇이 멀어도 그 봇");
        Assert.AreEqual(20L, BotDisplay.ChooseTarget(99, bots, 0, 0), "고른 봇이 시야에서 사라지면 가장 가까운 봇");
        Assert.IsNull(BotDisplay.ChooseTarget(null, [], 0, 0), "봇이 없으면 패널을 숨긴다");
    }

    [TestMethod]
    public void WaypointsSkipRepeatsAndStopAtTheLimit()
    {
        var path = new List<Packets.Position>();
        Assert.IsTrue(BotDisplay.TryAddWaypoint(path, 10, 10));
        Assert.IsFalse(BotDisplay.TryAddWaypoint(path, 10.5f, 10), "같은 자리를 두 번 찍지 않는다");
        for (var index = 1; index < BotDisplay.MaxWaypoints; index++)
        {
            Assert.IsTrue(BotDisplay.TryAddWaypoint(path, 10 + (index * 5), 10));
        }

        Assert.HasCount(BotDisplay.MaxWaypoints, path);
        Assert.IsFalse(BotDisplay.TryAddWaypoint(path, 500, 500), "C2WOfflineStart 상한");
    }

    [TestMethod]
    public void OfflineStartCarriesThePathAndTheSkill()
    {
        var body = new Packets.C2WOfflineStart([new Packets.Position(1, 2), new Packets.Position(3, 4)], 4).ToBytes();
        Assert.HasCount(2 + (8 * 2) + 1, body, "개수(uint16) + 지점 8바이트 x 2 + 기술 1");
        Assert.IsTrue(Packets.C2WOfflineStart.TryRead(body, out var read));
        Assert.HasCount(2, read.Waypoints);
        Assert.AreEqual((byte)4, read.AttackSkill);
    }
}
