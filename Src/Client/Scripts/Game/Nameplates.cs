using GameClient.Net;

namespace GameClient.Game;

/// <summary>다른 유닛 머리 위에 무엇을 띄울지. 왼쪽 상태 창에서 묶음마다 고른다.</summary>
public enum NameplateMode
{
    All,
    NameAndBar,
    NameOnly,
    BarOnly,
    Off,
}

/// <summary>플레이어·봇과 몬스터 묶음의 표시 단계. 내 캐릭터와 NPC 는 늘 그대로다.</summary>
public sealed class NameplateSettings
{
    public NameplateMode Players { get; set; } = NameplateMode.NameAndBar;

    public NameplateMode Monsters { get; set; } = NameplateMode.BarOnly;

    public NameplateMode For(UnitKind kind) => kind == UnitKind.Monster ? Monsters : Players;

    public void Set(UnitKind kind, NameplateMode mode)
    {
        if (kind == UnitKind.Monster)
        {
            Monsters = mode;
        }
        else
        {
            Players = mode;
        }
    }

    public static string Describe(NameplateMode mode) => mode switch
    {
        NameplateMode.All => "전부",
        NameplateMode.NameAndBar => "이름 + HP 막대",
        NameplateMode.NameOnly => "이름만",
        NameplateMode.BarOnly => "HP 막대만",
        _ => "끔",
    };

    public static bool IsNameShown(NameplateMode mode) =>
        mode is NameplateMode.All or NameplateMode.NameAndBar or NameplateMode.NameOnly;

    public static bool IsBarShown(NameplateMode mode) =>
        mode is NameplateMode.All or NameplateMode.NameAndBar or NameplateMode.BarOnly;
}
