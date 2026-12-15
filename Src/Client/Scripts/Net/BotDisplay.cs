namespace GameClient.Net;

/// <summary>
/// 서버 봇(오프라인 모드·개발 봇)을 화면에 그리는 데 쓰는 글과 고르기. Godot 을 모르게 두어 ClientTests 가 시험한다.
/// 서버는 봇의 행동 트리를 보내지 않는다: 상태 통지(BotState) 하나만 오고, 패널의 가지 목록은 enum 순서로 여기서 만든다
/// (bot.yml: 값 순서 = 트리 우선순위). 자세히: Docs/offline-mode.html
/// </summary>
public static class BotDisplay
{
    /// <summary>오프라인 시작에 실을 수 있는 경로 지점 수(C2WOfflineStart).</summary>
    public const Int32 MaxWaypoints = Packets.C2WOfflineStart.MaxWaypoints;

    /// <summary>이 거리 안에 같은 지점을 또 찍으면 무시한다(키를 두 번 눌러 같은 자리가 겹치지 않게).</summary>
    public const float MinWaypointGap = 2f;

    public static string KindTag(BotKind kind) => kind switch
    {
        BotKind.Offline => "[오프라인]",
        BotKind.Dev => "[봇]",
        _ => string.Empty,
    };

    public static string StateName(BotState state) => state switch
    {
        BotState.Dead => "쓰러짐",
        BotState.Resting => "쉬는 중",
        BotState.Looting => "줍는 중",
        BotState.Hunting => "사냥 중",
        BotState.Moving => "이동 중",
        _ => string.Empty,
    };

    /// <summary>머리 위 한 줄("[오프라인] 사냥 중"). 봇이 아니면 빈 문자열.</summary>
    public static string HeadLine(BotKind kind, BotState state)
    {
        if (kind == BotKind.None)
        {
            return string.Empty;
        }

        var name = StateName(state);
        return name.Length > 0 ? $"{KindTag(kind)} {name}" : KindTag(kind);
    }

    /// <summary>패널 세로 목록: 트리 맨 위 가지를 우선순위 순서로(None 제외). 지금 가지만 켠다.</summary>
    public static IReadOnlyList<(BotState State, string Name, bool Lit)> Branches(BotState current) =>
        [.. Enum.GetValues<BotState>()
            .Where(state => state != BotState.None)
            .OrderBy(state => (Byte)state)
            .Select(state => (state, StateName(state), state == current))];

    /// <summary>
    /// 패널이 볼 봇: 고른 봇이 아직 보이면 그 봇, 아니면 가장 가까운 봇. 봇이 없으면 null(패널을 숨긴다).
    /// </summary>
    public static Int64? ChooseTarget(Int64? selected, IEnumerable<(Int64 UnitId, float X, float Y)> bots, float myX,
        float myY)
    {
        Int64? nearest = null;
        var nearestDistance = float.MaxValue;
        foreach (var (unitId, x, y) in bots)
        {
            if (unitId == selected)
            {
                return unitId;
            }

            var distance = ((x - myX) * (x - myX)) + ((y - myY) * (y - myY));
            if (distance < nearestDistance)
            {
                (nearest, nearestDistance) = (unitId, distance);
            }
        }

        return nearest;
    }

    /// <summary>경로에 지점을 더한다. 꽉 찼거나 마지막 지점과 너무 가까우면 false.</summary>
    public static bool TryAddWaypoint(List<Packets.Position> waypoints, float x, float y)
    {
        if (waypoints.Count >= MaxWaypoints)
        {
            return false;
        }

        if (waypoints.Count > 0)
        {
            var last = waypoints[^1];
            if (((last.X - x) * (last.X - x)) + ((last.Y - y) * (last.Y - y)) < MinWaypointGap * MinWaypointGap)
            {
                return false;
            }
        }

        waypoints.Add(new Packets.Position(x, y));
        return true;
    }
}
