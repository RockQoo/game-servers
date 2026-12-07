using GameClient.Net;

namespace ClientTests;

/// <summary>
/// HUD 의 시야 안 유닛 수(<see cref="SightCounts"/>). 전에는 HUD 가 시야 안 다른 유닛 전부(몬스터·고스트 포함)를 "같은 존 플레이어"로 보였다.
/// 내 존 플레이어만 플레이어로 세고, 몬스터·룻·경계 너머(다른 존 유닛 = 고스트)는 따로 센다.
/// </summary>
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

    /// <summary>HUD 는 할당 없이 <see cref="SightCounts.Add"/> 로 접어 센다(리뷰 C1-07) -- <see cref="SightCounts.Count"/> 와 같은 값이다.</summary>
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
