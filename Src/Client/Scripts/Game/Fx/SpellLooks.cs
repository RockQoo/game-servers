using Godot;

namespace GameClient.Game.Fx;

/// <summary>
/// 기술마다 터지는 모습(전투 샌드박스에서 맞춘 크기·시간). 샌드박스와 게임 화면이 같은 함수를 부른다.
/// 크기는 m, 중심·시작은 바닥 높이 0 기준이다.
/// </summary>
public static class SpellLooks
{
    // 손(시전자 바닥 위치에서 앞·위), 가슴(맞는 쪽)
    public const float HandHeight = 1.2f;
    public const float HandForward = 0.5f;
    public const float ChestHeight = 0.9f;
    public const float BoltOrbRadius = 0.12f;
    private const float FireballOrbRadius = 0.3f;
    private const float MeteorOrbRadius = 1.1f;
    // 나는 구가 내려앉는 높이
    private const float FlyLandHeight = 0.3f;
    private const float PullBurstRadiusRatio = 0.5f;
    private const double BurstSeconds = 0.35;
    private const double MeteorBurstSeconds = 0.6;
    private const float BlinkBurstRadius = 1.2f;
    private const double BlinkBurstSeconds = 0.25;
    private const float MissLightningLength = 4f;
    private const float MissLightningDrop = 0.6f;
    // 운석이 떨어지기 시작하는 곳(중심에서)
    private static readonly Vector3 s_meteorFallOffset = new(-3f, 16f, 2f);

    public static Vector3 Hand(Vector3 feet, Vector3 forward) =>
        feet + (forward * HandForward) + new Vector3(0, HandHeight, 0);

    /// <summary>화염구: 손에서 중심으로 seconds 동안 난다(터짐은 <see cref="Burst"/>).</summary>
    public static MeshInstance3D Fireball(Node parent, Vector3 hand, Vector3 center, double seconds, Color tint) =>
        SpellVfx.Fly(parent, hand, center + new Vector3(0, FlyLandHeight, 0), seconds, tint, FireballOrbRadius);

    /// <summary>운석: 하늘에서 중심으로 seconds 동안 떨어진다(취소되면 돌려준 구를 지운다).</summary>
    public static MeshInstance3D Meteor(Node parent, Vector3 center, double seconds, Color tint) =>
        SpellVfx.Fly(parent, center + s_meteorFallOffset, center + new Vector3(0, FlyLandHeight, 0), seconds, tint,
            MeteorOrbRadius);

    /// <summary>원 범위 터짐. 끌어당기기는 반지름 절반, 운석은 길게.</summary>
    public static void Burst(Node parent, Vector3 center, float radius, Color tint, bool isPull, bool isMeteor) =>
        SpellVfx.Burst(parent, center, isPull ? radius * PullBurstRadiusRatio : radius, tint,
            isMeteor ? MeteorBurstSeconds : BurstSeconds);

    /// <summary>얼음 창: 결정이 앞으로 뻗고 바닥 띠가 번쩍인다.</summary>
    public static void IceSpear(Node parent, Vector3 origin, Vector3 direction, float length, float width, Color tint)
    {
        SpellVfx.Spike(parent, origin, direction, length, tint);
        SpellVfx.Flash(parent, SpellVfx.Strip(length, width), origin, SpellVfx.FacingOf(direction), tint);
    }

    /// <summary>냉기 분사: 바닥 부채꼴이 번쩍인다.</summary>
    public static void FrostBreath(Node parent, Vector3 origin, Vector3 direction, float radius, float arcDegrees,
        Color tint) =>
        SpellVfx.Flash(parent, SpellVfx.Sector(0, radius, arcDegrees), origin, SpellVfx.FacingOf(direction), tint);

    /// <summary>점멸: 사라지는 자리와 나타나는 자리에 하나씩.</summary>
    public static void BlinkPuff(Node parent, Vector3 at, Color tint) =>
        SpellVfx.Burst(parent, at, BlinkBurstRadius, tint, BlinkBurstSeconds);

    /// <summary>연쇄 번개가 아무도 못 맞혔을 때: 손에서 허공으로 짧게.</summary>
    public static void MissLightning(Node parent, Vector3 hand, Vector3 forward, Color tint) =>
        SpellVfx.Lightning(parent, hand,
            hand + (forward * MissLightningLength) + new Vector3(0, -MissLightningDrop, 0), tint, 0);
}
