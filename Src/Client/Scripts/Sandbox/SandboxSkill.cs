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
    // ArcDegrees 가 이 값이면 둘레 전부
    public const float FullCircleDegrees = 360f;

    // ---- 기사 기술 조정 값(타격 시점은 클립 초, 거리는 m, 쿨다운·히트스톱은 초) ----
    // 베기
    private const float SlashHitSeconds = 0.25f;
    private const float SlashRangeMeters = 2.4f;
    private const Int32 SlashDamage = 18;
    // 올려 베기
    private const float RisingSlashHitSeconds = 0.27f;
    private const float RisingSlashRangeMeters = 2.4f;
    private const float RisingSlashArcDegrees = 140f;
    private const Int32 RisingSlashDamage = 22;
    // 회전 베기(둘레 전부)
    private const float SpinSlashHitSeconds = 0.65f;
    private const float SpinSlashRangeMeters = 2.8f;
    private const Int32 SpinSlashDamage = 34;
    private const float SpinSlashKnockbackMeters = 1.5f;
    private const float SpinSlashHitStopSeconds = 0.08f;
    private const float SpinSlashShakeMeters = 0.1f;
    // 연속 베기
    private const float ComboSlashHit1Seconds = 0.25f;
    private const float ComboSlashHit2Seconds = 0.73f;
    private const float ComboSlashHit3Seconds = 1.55f;
    private const float ComboSlashRangeMeters = 2.5f;
    private const Int32 ComboSlashDamage = 15;
    private const Int32 ComboSlashCooldownSeconds = 5;
    // 강타 연속
    private const float HeavyComboHit1Seconds = 0.42f;
    private const float HeavyComboHit2Seconds = 1.18f;
    private const float HeavyComboHit3Seconds = 1.83f;
    private const float HeavyComboHit4Seconds = 2.6f;
    private const float HeavyComboRangeMeters = 2.8f;
    private const float HeavyComboArcDegrees = 150f;
    private const Int32 HeavyComboDamage = 24;
    private const Int32 HeavyComboCooldownSeconds = 8;
    private const float HeavyComboKnockbackMeters = 2.5f;
    private const float HeavyComboHitStopSeconds = 0.08f;
    private const float HeavyComboShakeMeters = 0.12f;
    // 돌진 베기
    private const float DashSlashHitSeconds = 0.33f;
    private const float DashSlashRangeMeters = 2.5f;
    private const Int32 DashSlashDamage = 30;
    private const Int32 DashSlashCooldownSeconds = 4;
    private const float DashSlashLungeMeters = 5f;
    private const float DashSlashLungeFromSeconds = 0.05f;
    private const float DashSlashLungeToSeconds = 0.35f;
    private const float DashSlashHitStopSeconds = 0.07f;
    private const float DashSlashShakeMeters = 0.1f;
    // 방패 치기
    private const float ShieldBashHitSeconds = 0.6f;
    private const float ShieldBashRangeMeters = 2.0f;
    private const float ShieldBashArcDegrees = 100f;
    private const Int32 ShieldBashDamage = 12;
    private const Int32 ShieldBashCooldownSeconds = 3;
    private const float ShieldBashKnockbackMeters = 3f;
    private const float ShieldBashHitStopSeconds = 0.08f;
    private const float ShieldBashShakeMeters = 0.12f;
    // 방패 돌진
    private const float ShieldDashHitSeconds = 0.55f;
    private const float ShieldDashRangeMeters = 2.0f;
    private const float ShieldDashArcDegrees = 100f;
    private const Int32 ShieldDashDamage = 18;
    private const Int32 ShieldDashCooldownSeconds = 6;
    private const float ShieldDashKnockbackMeters = 4f;
    private const float ShieldDashLungeMeters = 4f;
    private const float ShieldDashLungeFromSeconds = 0.05f;
    private const float ShieldDashLungeToSeconds = 0.6f;
    private const float ShieldDashHitStopSeconds = 0.09f;
    private const float ShieldDashShakeMeters = 0.14f;
    // 어깨 치기
    private const float ShoulderChargeHitSeconds = 0.27f;
    private const float ShoulderChargeRangeMeters = 2.0f;
    private const float ShoulderChargeArcDegrees = 90f;
    private const Int32 ShoulderChargeDamage = 10;
    private const Int32 ShoulderChargeCooldownSeconds = 2;
    private const float ShoulderChargeKnockbackMeters = 1.5f;
    // 던지기 세 가지가 같은 throw 클립이라 손을 떠나는 때가 같다
    private const float ThrowReleaseSeconds = 0.38f;
    // 단검 던지기
    private const float KnifeThrowClipSpeed = 1.4f;
    private const float KnifeThrowRangeMeters = 16f;
    private const Int32 KnifeThrowDamage = 16;
    private const double KnifeThrowCooldownSeconds = 0.6;
    // m/s
    private const float KnifeThrowProjectileSpeed = 28f;
    private const float KnifeThrowHitStopSeconds = 0.03f;
    private const float KnifeThrowShakeMeters = 0.03f;
    // 도끼 세 자루
    private const float AxeThrowRangeMeters = 12f;
    private const Int32 AxeThrowDamage = 14;
    private const Int32 AxeThrowCooldownSeconds = 4;
    // m/s
    private const float AxeThrowProjectileSpeed = 16f;
    private const float AxeThrowProjectileWidthMeters = 0.4f;
    private const Int32 AxeThrowCount = 3;
    private const float AxeThrowSpreadDegrees = 30f;
    // 관통 창
    private const float SpearThrowClipSpeed = 0.8f;
    private const float SpearThrowRangeMeters = 20f;
    private const Int32 SpearThrowDamage = 40;
    private const Int32 SpearThrowCooldownSeconds = 6;
    // m/s
    private const float SpearThrowProjectileSpeed = 24f;
    private const float SpearThrowProjectileWidthMeters = 0.45f;
    private const float SpearThrowKnockbackMeters = 3f;
    private const float SpearThrowHitStopSeconds = 0.09f;
    private const float SpearThrowShakeMeters = 0.14f;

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
        new()
        {
            Name = "베기", Clip = "attack", HitTimes = [SlashHitSeconds], Range = SlashRangeMeters, Damage = SlashDamage,
        },
        new()
        {
            Name = "올려 베기", Clip = "slash_b", HitTimes = [RisingSlashHitSeconds], Range = RisingSlashRangeMeters,
            ArcDegrees = RisingSlashArcDegrees, Damage = RisingSlashDamage,
        },
        new()
        {
            Name = "회전 베기", Clip = "slash_c", HitTimes = [SpinSlashHitSeconds], Range = SpinSlashRangeMeters,
            ArcDegrees = FullCircleDegrees, Damage = SpinSlashDamage,
            Knockback = SpinSlashKnockbackMeters, HitStop = SpinSlashHitStopSeconds, Shake = SpinSlashShakeMeters,
        },
    ];

    public const double ChainGrace = 0.45;

    public static readonly SandboxSkill[] QuickSlots =
    [
        new()
        {
            Name = "연속 베기", Clip = "combo",
            HitTimes = [ComboSlashHit1Seconds, ComboSlashHit2Seconds, ComboSlashHit3Seconds],
            Range = ComboSlashRangeMeters, Damage = ComboSlashDamage,
            Cooldown = ComboSlashCooldownSeconds,
        },
        new()
        {
            Name = "강타 연속", Clip = "heavy_combo",
            HitTimes = [HeavyComboHit1Seconds, HeavyComboHit2Seconds, HeavyComboHit3Seconds, HeavyComboHit4Seconds],
            Range = HeavyComboRangeMeters,
            ArcDegrees = HeavyComboArcDegrees, Damage = HeavyComboDamage, Cooldown = HeavyComboCooldownSeconds,
            Knockback = HeavyComboKnockbackMeters, HitStop = HeavyComboHitStopSeconds, Shake = HeavyComboShakeMeters,
        },
        new()
        {
            Name = "돌진 베기", Clip = "sword_dash", HitTimes = [DashSlashHitSeconds], Range = DashSlashRangeMeters,
            Damage = DashSlashDamage, Cooldown = DashSlashCooldownSeconds,
            Lunge = DashSlashLungeMeters, LungeFrom = DashSlashLungeFromSeconds, LungeTo = DashSlashLungeToSeconds,
            HitStop = DashSlashHitStopSeconds, Shake = DashSlashShakeMeters,
        },
        new()
        {
            Name = "방패 치기", Clip = "shield_bash", HitTimes = [ShieldBashHitSeconds], Range = ShieldBashRangeMeters,
            ArcDegrees = ShieldBashArcDegrees, Damage = ShieldBashDamage,
            Cooldown = ShieldBashCooldownSeconds, Knockback = ShieldBashKnockbackMeters,
            HitStop = ShieldBashHitStopSeconds, Shake = ShieldBashShakeMeters,
        },
        new()
        {
            Name = "방패 돌진", Clip = "shield_dash", HitTimes = [ShieldDashHitSeconds], HasContactHit = true,
            Range = ShieldDashRangeMeters,
            ArcDegrees = ShieldDashArcDegrees, Damage = ShieldDashDamage, Cooldown = ShieldDashCooldownSeconds,
            Knockback = ShieldDashKnockbackMeters, Lunge = ShieldDashLungeMeters,
            LungeFrom = ShieldDashLungeFromSeconds, LungeTo = ShieldDashLungeToSeconds,
            HitStop = ShieldDashHitStopSeconds, Shake = ShieldDashShakeMeters,
        },
        new()
        {
            Name = "어깨 치기", Clip = "hook_punch", HitTimes = [ShoulderChargeHitSeconds],
            Range = ShoulderChargeRangeMeters, ArcDegrees = ShoulderChargeArcDegrees, Damage = ShoulderChargeDamage,
            Cooldown = ShoulderChargeCooldownSeconds, Knockback = ShoulderChargeKnockbackMeters,
        },
        new()
        {
            Name = "단검 던지기", Clip = "throw", Speed = KnifeThrowClipSpeed, HitTimes = [ThrowReleaseSeconds],
            Range = KnifeThrowRangeMeters, Damage = KnifeThrowDamage, Cooldown = KnifeThrowCooldownSeconds,
            Projectile = "proj_knife", ProjectileSpeed = KnifeThrowProjectileSpeed,
            HitStop = KnifeThrowHitStopSeconds, Shake = KnifeThrowShakeMeters,
        },
        new()
        {
            Name = "도끼 세 자루", Clip = "throw", HitTimes = [ThrowReleaseSeconds], Range = AxeThrowRangeMeters,
            Damage = AxeThrowDamage, Cooldown = AxeThrowCooldownSeconds,
            Projectile = "proj_hand_axe", ProjectileSpeed = AxeThrowProjectileSpeed,
            ProjectileWidth = AxeThrowProjectileWidthMeters, Count = AxeThrowCount,
            SpreadDegrees = AxeThrowSpreadDegrees,
            IsSpinning = true,
        },
        new()
        {
            Name = "관통 창", Clip = "throw", Speed = SpearThrowClipSpeed, HitTimes = [ThrowReleaseSeconds],
            Range = SpearThrowRangeMeters, Damage = SpearThrowDamage, Cooldown = SpearThrowCooldownSeconds,
            Projectile = "proj_spear", ProjectileSpeed = SpearThrowProjectileSpeed,
            ProjectileWidth = SpearThrowProjectileWidthMeters, IsPiercing = true,
            IsLongAxisX = true,
            Knockback = SpearThrowKnockbackMeters, HitStop = SpearThrowHitStopSeconds, Shake = SpearThrowShakeMeters,
        },
    ];
}
