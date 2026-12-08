using GameClient.Net;

namespace ClientTests;

// 내 존 플레이어만 플레이어로 센다: 몬스터·룻·고스트(다른 존 유닛)를 같은 존 플레이어로 세지 않는다.
[TestClass]
public sealed class SightCountsTests
{
    private const uint MyZone = 1;

    [TestMethod]
    public void CountsOnlySameZonePlayersAsPlayers()
    {
        var units = new (UnitKind, uint)[]
        {
            (UnitKind.Player, MyZone), (UnitKind.Player, MyZone),
            (UnitKind.Monster, MyZone), (UnitKind.Monster, MyZone), (UnitKind.Monster, MyZone),
            (UnitKind.Player, 2), (UnitKind.Monster, 2),   // 옆 존이 넘겨 준 고스트
        };

        var counts = SightCounts.Count(units, loots: 4, MyZone);

        Assert.AreEqual(new SightCounts(Players: 2, Monsters: 3, Loots: 4, Ghosts: 2), counts);
        Assert.AreEqual("시야 안  플레이어 2명 · 몬스터 3 · 룻 4 · 경계 너머 2", counts.ToHudText());
    }

    // HUD 는 할당 없이 Add 로 접어 센다.
    [TestMethod]
    public void AddingOneByOneMatchesCount()
    {
        var units = new (UnitKind Kind, uint Zone)[]
        {
            (UnitKind.Player, MyZone), (UnitKind.Monster, MyZone), (UnitKind.Monster, MyZone),
            (UnitKind.Loot, MyZone),   // 룻은 따로 받은 수로 센다(여기선 더하지 않는다)
            (UnitKind.Player, 3), (UnitKind.Monster, 2),
        };

        var folded = new SightCounts(0, 0, 5, 0);
        foreach (var (kind, zone) in units)
        {
            folded = folded.Add(kind, zone, MyZone);
        }

        Assert.AreEqual(SightCounts.Count(units, loots: 5, MyZone), folded);
        Assert.AreEqual(new SightCounts(Players: 1, Monsters: 2, Loots: 5, Ghosts: 2), folded);
    }

    [TestMethod]
    public void EmptySightIsAllZero()
    {
        Assert.AreEqual(new SightCounts(0, 0, 0, 0), SightCounts.Count([], loots: 0, MyZone));
    }
}
