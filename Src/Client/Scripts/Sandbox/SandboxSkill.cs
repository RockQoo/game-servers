using Godot;

namespace GameClient.Sandbox;

/// <summary>마법 범위 모양. None 이면 근접(부채꼴 Range·ArcDegrees) 또는 투사체.</summary>
public enum SandboxArea
{
    None,
    // 마우스 위치(CastRange 안) 둘레 AreaRadius
    Circle,
    // 내 앞 Range·ArcDegrees
    Cone,
    // 내 앞 Range 길이, AreaWidth 폭
    Line,
}

/// <summary>
/// 기술 하나. 클립은 knight.glb 안의 이름(Tools/Polyfork/models.json).
/// 타격 시점(HitTimes, 클립 초)은 Godot 에서 잰 손(칼)·방패 속도의 정점이다. 투사체면 손을 떠나는 때다.
/// </summary>
public sealed class SandboxSkill
{
    public required string Name { get; init; }
    public required string Clip { get; init; }
    public required float[] HitTimes { get; init; }
    public required float Range { get; init; }
    // 360 = 둘레 전부. 투사체는 보지 않는다
    public float ArcDegrees { get; init; } = 120f;
    public required Int32 Damage { get; init; }
    public double Cooldown { get; init; }
    // 클립 재생 배속
    public float Speed { get; init; } = 1f;
    // 마지막 타격에만, m
    public float Knockback { get; init; }
    // 초(실제 시간)
    public float HitStop { get; init; } = 0.05f;
    // m
    public float Shake { get; init; } = 0.06f;

    // 돌진: 클립 시간 LungeFrom~LungeTo 동안 앞으로 Lunge m(대상에 닿으면 멈춘다).
    public float Lunge { get; init; }
    public float LungeFrom { get; init; }
    public float LungeTo { get; init; }
    // 돌진 중 대상에 닿는 순간 첫 타격(닿지 않으면 HitTimes 에)
    public bool HasContactHit { get; init; }

    // 투사체: Projectile 이 모델 이름(소품, models.json props)이면 HitTimes 마다 Count 개를 Spread 도 부채꼴로 던진다.
    public string? Projectile { get; init; }
    // m/s
    public float ProjectileSpeed { get; init; } = 20f;
    // 맞는 폭(반지름), m
    public float ProjectileWidth { get; init; } = 0.3f;
    public Int32 Count { get; init; } = 1;
    public float SpreadDegrees { get; init; }
    // 맞혀도 끝까지 날아간다
    public bool IsPiercing { get; init; }
    // 날며 앞뒤로 돈다(도끼)
    public bool IsSpinning { get; init; }
    // 모델이 X 로 긴가(창). 아니면 Y 로 길다(칼·도끼)
    public bool IsLongAxisX { get; init; }

    // 마법: 키를 누르고 있으면 범위를 보이고(조준), 떼면 Channel 초 시전 → 클립 → HitTimes 에 판정 요청 → Delay 초 뒤 터진다.
    public SandboxArea Area { get; init; }
    // Circle 중심을 둘 수 있는 거리, m
    public float CastRange { get; init; }
    public float AreaRadius { get; init; }
    public float AreaWidth { get; init; }
    // 떼고 나서 서서 모으는 시간(움직이면 취소)
    public double Channel { get; init; }
    // 판정 요청 뒤 터지기까지(서버도 이 시각에 판정)
    public double Delay { get; init; }
    // 하늘에서 떨어진다(운석). 아니면 손에서 날아간다
    public bool IsFalling { get; init; }
    // 넉백 대신 중심으로 끌어당긴다
    public bool IsPulling { get; init; }
    // 판정 없이 그 자리로 순간이동
    public bool IsBlink { get; init; }
    public Color Tint { get; init; } = new(1f, 0.6f, 0.2f);

    // 연쇄(체인 라이트닝): 마우스 쪽 ArcDegrees·Range 안 첫 대상에서 ChainRange 안 다음 대상으로 Count 번까지 튄다.
    public bool IsChain { get; init; }
    public float ChainRange { get; init; } = 5f;
    public double ChainStep { get; init; } = 0.1;
    public float ChainFalloff { get; init; } = 0.8f;

    public bool IsAimed => Area != SandboxArea.None;

    /// <summary>마지막 타격 뒤 이만큼 지나면 이동·구르기·다른 기술로 끊을 수 있다(클립 초).</summary>
    public float RecoverAfterLastHit { get; init; } = 0.12f;

    public float CancelableAt => HitTimes[^1] + RecoverAfterLastHit;

    /// <summary>우클릭 연타: 앞 동작이 끊을 수 있게 된 뒤 <see cref="ChainGrace"/> 안에 다시 누르면 다음 단계.</summary>
    public static readonly SandboxSkill[] BasicChainSkills =
    [
        new() { Name = "베기", Clip = "attack", HitTimes = [0.25f], Range = 2.4f, Damage = 18 },
        new() { Name = "올려 베기", Clip = "slash_b", HitTimes = [0.27f], Range = 2.4f, ArcDegrees = 140f, Damage = 22 },
        new() { Name = "회전 베기", Clip = "slash_c", HitTimes = [0.65f], Range = 2.8f, ArcDegrees = 360f, Damage = 34,
            Knockback = 1.5f, HitStop = 0.08f, Shake = 0.1f },
    ];

    public const double ChainGrace = 0.45;

    public static readonly SandboxSkill[] QuickSlots =
    [
        new() { Name = "연속 베기", Clip = "combo", HitTimes = [0.25f, 0.73f, 1.55f], Range = 2.5f, Damage = 15,
            Cooldown = 5 },
        new()
        {
            Name = "강타 연속", Clip = "heavy_combo", HitTimes = [0.42f, 1.18f, 1.83f, 2.6f], Range = 2.8f,
            ArcDegrees = 150f, Damage = 24, Cooldown = 8,
            Knockback = 2.5f, HitStop = 0.08f, Shake = 0.12f,
        },
        new()
        {
            Name = "돌진 베기", Clip = "sword_dash", HitTimes = [0.33f], Range = 2.5f, Damage = 30, Cooldown = 4,
            Lunge = 5f, LungeFrom = 0.05f, LungeTo = 0.35f, HitStop = 0.07f, Shake = 0.1f,
        },
        new() { Name = "방패 치기", Clip = "shield_bash", HitTimes = [0.6f], Range = 2.0f, ArcDegrees = 100f, Damage = 12,
            Cooldown = 3, Knockback = 3f, HitStop = 0.08f, Shake = 0.12f },
        new()
        {
            Name = "방패 돌진", Clip = "shield_dash", HitTimes = [0.55f], HasContactHit = true, Range = 2.0f,
            ArcDegrees = 100f, Damage = 18, Cooldown = 6,
            Knockback = 4f, Lunge = 4f, LungeFrom = 0.05f, LungeTo = 0.6f, HitStop = 0.09f, Shake = 0.14f,
        },
        new() { Name = "어깨 치기", Clip = "hook_punch", HitTimes = [0.27f], Range = 2.0f, ArcDegrees = 90f, Damage = 10,
            Cooldown = 2, Knockback = 1.5f },
        new()
        {
            Name = "단검 던지기", Clip = "throw", Speed = 1.4f, HitTimes = [0.38f], Range = 16f, Damage = 16, Cooldown = 0.6,
            Projectile = "proj_knife", ProjectileSpeed = 28f, HitStop = 0.03f, Shake = 0.03f,
        },
        new()
        {
            Name = "도끼 세 자루", Clip = "throw", HitTimes = [0.38f], Range = 12f, Damage = 14, Cooldown = 4,
            Projectile = "proj_hand_axe", ProjectileSpeed = 16f, ProjectileWidth = 0.4f, Count = 3, SpreadDegrees = 30f,
            IsSpinning = true,
        },
        new()
        {
            Name = "관통 창", Clip = "throw", Speed = 0.8f, HitTimes = [0.38f], Range = 20f, Damage = 40, Cooldown = 6,
            Projectile = "proj_spear", ProjectileSpeed = 24f, ProjectileWidth = 0.45f, IsPiercing = true,
            IsLongAxisX = true,
            Knockback = 3f, HitStop = 0.09f, Shake = 0.14f,
        },
    ];
}
