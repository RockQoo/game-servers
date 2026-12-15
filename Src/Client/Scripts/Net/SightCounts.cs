namespace GameClient.Net;

/// <summary>
/// 서버는 시야(5x5 칸) 안 유닛만 출현 통지로 주므로 존 전체가 아니라 시야 안 수다.
/// 다른 존 유닛(고스트)은 종류와 상관없이 "경계 너머"로 따로 센다. Godot 을 모르는 코드라 ClientTests 가 본다.
/// </summary>
public readonly record struct SightCounts(Int32 Players, Int32 Monsters, Int32 Loots, Int32 Ghosts)
{
    /// <summary>units 에 나는 넣지 않는다.</summary>
    public static SightCounts Count(IEnumerable<(UnitKind Kind, UInt32 Zone)> units, Int32 loots, UInt32 myZone)
    {
        var counts = new SightCounts(0, 0, loots, 0);
        foreach (var (kind, zone) in units)
        {
            counts = counts.Add(kind, zone, myZone);
        }

        return counts;
    }

    /// <summary>
    /// HUD 는 매 프레임 유닛 사전을 바로 돌며 이것으로 센다: <see cref="Count"/> 에 LINQ 로 넘기면 반복자·열거자 박싱이 프레임마다 생긴다.
    /// </summary>
    public SightCounts Add(UnitKind kind, UInt32 zone, UInt32 myZone)
    {
        if (zone != myZone)
        {
            return this with { Ghosts = Ghosts + 1 };
        }

        return kind switch
        {
            UnitKind.Player => this with { Players = Players + 1 },
            UnitKind.Monster => this with { Monsters = Monsters + 1 },
            _ => this,
        };
    }

    public string ToHudText() => $"시야 안  플레이어 {Players}명 · 몬스터 {Monsters} · 룻 {Loots} · 경계 너머 {Ghosts}";
}
