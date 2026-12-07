namespace GameClient.Net;

/// <summary>
/// HUD 의 시야 안 유닛 수(Godot 을 모르는 코드, ClientTests 가 본다). 서버는 시야(5x5 칸) 안 유닛만 출현 통지로 주므로 존 전체가 아니라 시야 안이다.
/// 플레이어·몬스터는 내 존에 있는 것만 세고, 다른 존에 있는 것(옆 존이 넘겨 준 고스트)은 종류와 상관없이 "경계 너머"로 따로 센다.
/// 룻은 출현 통지가 따로 모은 목록(<c>WorldScreen.loots_</c>)의 수를 그대로 받는다.
/// (전에는 HUD 가 플레이어·몬스터·고스트를 다 합친 수를 "같은 존 플레이어"로 보였다.)
/// </summary>
public readonly record struct SightCounts(int Players, int Monsters, int Loots, int Ghosts)
{
    /// <summary>시야 안 다른 유닛(종류, 있는 존)과 룻 수로 센다. 나는 넣지 않는다.</summary>
    public static SightCounts Count(IEnumerable<(UnitKind Kind, uint Zone)> units, int loots, uint myZone)
    {
        var counts = new SightCounts(0, 0, loots, 0);
        foreach (var (kind, zone) in units)
        {
            counts = counts.Add(kind, zone, myZone);
        }

        return counts;
    }

    /// <summary>
    /// 유닛 하나를 더한 값(할당 없음). HUD 는 매 프레임 시야 안 유닛 사전을 바로 돌며 이것으로 센다 --
    /// <see cref="Count"/> 에 LINQ 로 넘기면 반복자·열거자 박싱이 프레임마다 생긴다(리뷰 C1-07).
    /// </summary>
    public SightCounts Add(UnitKind kind, uint zone, uint myZone)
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

    /// <summary>HUD 한 줄.</summary>
    public string ToHudText() => $"시야 안  플레이어 {Players}명 · 몬스터 {Monsters} · 룻 {Loots} · 경계 너머 {Ghosts}";
}
