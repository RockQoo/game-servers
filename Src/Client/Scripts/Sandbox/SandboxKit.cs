using Godot;

namespace GameClient.Sandbox;

/// <summary>직업 하나의 모델·클립·기술 묶음. Tab 으로 바꾼다.</summary>
public sealed class SandboxKit
{
    /// <summary>투사체 모델 이름 대신 쓰면 빛나는 구를 날린다(마법 화살).</summary>
    public const string Bolt = "bolt";

    // Spell cast 는 손이 거의 움직이지 않는 자세라(Godot 에서 잰 손 위치 변화 1cm 안) 자세가 잡힌 직후를 발사로 본다.
    private const float CastAt = 0.12f;

    // ---- 마법사 기술 조정 값(거리는 m, 쿨다운·지연·히트스톱은 초) ----
    // 마법 화살
    private const float MagicBoltRangeMeters = 14f;
    private const Int32 MagicBoltDamage = 12;
    private const float MagicBoltRecoverSeconds = 0.1f;
    // m/s
    private const float MagicBoltProjectileSpeed = 22f;
    private const float MagicBoltProjectileWidthMeters = 0.35f;
    private const float MagicBoltHitStopSeconds = 0.03f;
    private const float MagicBoltShakeMeters = 0.03f;
    // 화염구
    private const Int32 FireballDamage = 40;
    private const Int32 FireballCooldownSeconds = 3;
    private const float FireballCastRangeMeters = 12f;
    private const float FireballAreaRadiusMeters = 3f;
    private const double FireballDelaySeconds = 0.35;
    private const float FireballKnockbackMeters = 2f;
    private const float FireballHitStopSeconds = 0.08f;
    private const float FireballShakeMeters = 0.12f;
    // 얼음 창
    private const float IceSpearRangeMeters = 14f;
    private const Int32 IceSpearDamage = 30;
    private const Int32 IceSpearCooldownSeconds = 4;
    private const float IceSpearWidthMeters = 1.2f;
    private const double IceSpearDelaySeconds = 0.12;
    private const float IceSpearKnockbackMeters = 1f;
    // 냉기 분사
    private const float FrostBreathRangeMeters = 6f;
    private const float FrostBreathArcDegrees = 70f;
    private const Int32 FrostBreathDamage = 25;
    private const Int32 FrostBreathCooldownSeconds = 3;
    private const double FrostBreathDelaySeconds = 0.1;
    private const float FrostBreathKnockbackMeters = 1f;
    // 운석
    private const Int32 MeteorDamage = 90;
    private const Int32 MeteorCooldownSeconds = 10;
    private const float MeteorCastRangeMeters = 14f;
    private const float MeteorAreaRadiusMeters = 4.5f;
    private const double MeteorChannelSeconds = 1.5;
    private const double MeteorDelaySeconds = 1.0;
    private const float MeteorKnockbackMeters = 3f;
    private const float MeteorHitStopSeconds = 0.12f;
    private const float MeteorShakeMeters = 0.25f;
    // 점멸
    private const Int32 BlinkCooldownSeconds = 3;
    private const float BlinkCastRangeMeters = 8f;
    private const float BlinkAreaRadiusMeters = 0.6f;
    // 끌어당기기
    private const Int32 PullDamage = 8;
    private const Int32 PullCooldownSeconds = 6;
    private const float PullCastRangeMeters = 10f;
    private const float PullAreaRadiusMeters = 4f;
    private const double PullDelaySeconds = 0.4;
    private const float PullHitStopSeconds = 0.05f;
    private const float PullShakeMeters = 0.08f;
    // 연쇄 번개
    private const float ChainLightningRangeMeters = 12f;
    private const float ChainLightningArcDegrees = 60f;
    private const Int32 ChainLightningDamage = 30;
    private const Int32 ChainLightningCooldownSeconds = 5;
    // 튀는 횟수(첫 대상 포함)
    private const Int32 ChainLightningCount = 4;
    private const float ChainLightningChainRangeMeters = 5f;
    private const float ChainLightningHitStopSeconds = 0.04f;
    private const float ChainLightningShakeMeters = 0.05f;

    // 색은 Mage 보다 먼저 만들어져야 해서(정적 필드는 적힌 차례로 초기화) Mage 위에 둔다.
    private static readonly Color s_blinkTint = new(0.75f, 0.6f, 1f);
    private static readonly Color s_magicBoltTint = new(0.55f, 0.75f, 1f);
    private static readonly Color s_iceSpearTint = new(0.5f, 0.85f, 1f);
    private static readonly Color s_frostBreathTint = new(0.7f, 0.9f, 1f);
    private static readonly Color s_meteorTint = new(1f, 0.35f, 0.1f);
    private static readonly Color s_pullTint = new(0.65f, 0.35f, 1f);
    private static readonly Color s_chainLightningTint = new(0.75f, 0.85f, 1f);

    public required string Name { get; init; }
    public required string Model { get; init; }
    public required string Idle { get; init; }
    public required string[] Loops { get; init; }
    public required SandboxSkill[] BasicSkills { get; init; }
    public required SandboxSkill[] Slots { get; init; }

    /// <summary>두 번 누르기 회피를 구르기 대신 짧은 점멸로(이 색의 점멸 효과). null 이면 구르기.</summary>
    public Color? DodgeBlink { get; init; }

    public static readonly SandboxKit Knight = new()
    {
        Name = "기사",
        Model = "knight",
        Idle = "idle",
        Loops = ["idle", "walk", "run"],
        BasicSkills = SandboxSkill.BasicChainSkills,
        Slots = SandboxSkill.QuickSlots,
    };

    public static readonly SandboxKit Mage = new()
    {
        Name = "마법사",
        Model = "mage",
        Idle = "rest",
        Loops = ["rest", "idle", "walk", "run"],
        DodgeBlink = s_blinkTint,
        BasicSkills =
        [
            new()
            {
                Name = "마법 화살", Clip = "attack", HitTimes = [CastAt], Range = MagicBoltRangeMeters,
                Damage = MagicBoltDamage,
                RecoverAfterLastHit = MagicBoltRecoverSeconds,
                Projectile = Bolt, ProjectileSpeed = MagicBoltProjectileSpeed,
                ProjectileWidth = MagicBoltProjectileWidthMeters, HitStop = MagicBoltHitStopSeconds,
                Shake = MagicBoltShakeMeters,
                Tint = s_magicBoltTint,
            },
        ],
        Slots =
        [
            new()
            {
                Name = "화염구", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = FireballDamage,
                Cooldown = FireballCooldownSeconds,
                Area = SandboxArea.Circle, CastRange = FireballCastRangeMeters, AreaRadius = FireballAreaRadiusMeters,
                Delay = FireballDelaySeconds, Knockback = FireballKnockbackMeters,
                HitStop = FireballHitStopSeconds, Shake = FireballShakeMeters,
            },
            new()
            {
                Name = "얼음 창", Clip = "attack", HitTimes = [CastAt], Range = IceSpearRangeMeters,
                Damage = IceSpearDamage, Cooldown = IceSpearCooldownSeconds,
                Area = SandboxArea.Line, AreaWidth = IceSpearWidthMeters, Delay = IceSpearDelaySeconds,
                Knockback = IceSpearKnockbackMeters,
                Tint = s_iceSpearTint,
            },
            new()
            {
                Name = "냉기 분사", Clip = "attack", HitTimes = [CastAt], Range = FrostBreathRangeMeters,
                ArcDegrees = FrostBreathArcDegrees, Damage = FrostBreathDamage,
                Cooldown = FrostBreathCooldownSeconds,
                Area = SandboxArea.Cone, Delay = FrostBreathDelaySeconds, Knockback = FrostBreathKnockbackMeters,
                Tint = s_frostBreathTint,
            },
            new()
            {
                Name = "운석", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = MeteorDamage,
                Cooldown = MeteorCooldownSeconds,
                Area = SandboxArea.Circle, CastRange = MeteorCastRangeMeters, AreaRadius = MeteorAreaRadiusMeters,
                Channel = MeteorChannelSeconds, Delay = MeteorDelaySeconds,
                IsFalling = true,
                Knockback = MeteorKnockbackMeters, HitStop = MeteorHitStopSeconds, Shake = MeteorShakeMeters,
                Tint = s_meteorTint,
            },
            new()
            {
                Name = "점멸", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = 0,
                Cooldown = BlinkCooldownSeconds,
                Area = SandboxArea.Circle, CastRange = BlinkCastRangeMeters, AreaRadius = BlinkAreaRadiusMeters,
                IsBlink = true, Tint = s_blinkTint,
            },
            new()
            {
                Name = "끌어당기기", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = PullDamage,
                Cooldown = PullCooldownSeconds,
                Area = SandboxArea.Circle, CastRange = PullCastRangeMeters, AreaRadius = PullAreaRadiusMeters,
                Delay = PullDelaySeconds, IsPulling = true,
                HitStop = PullHitStopSeconds,
                Shake = PullShakeMeters,
                Tint = s_pullTint,
            },
            new()
            {
                Name = "연쇄 번개", Clip = "attack", HitTimes = [CastAt], Range = ChainLightningRangeMeters,
                ArcDegrees = ChainLightningArcDegrees, Damage = ChainLightningDamage,
                Cooldown = ChainLightningCooldownSeconds,
                IsChain = true, Count = ChainLightningCount, ChainRange = ChainLightningChainRangeMeters,
                HitStop = ChainLightningHitStopSeconds, Shake = ChainLightningShakeMeters,
                Tint = s_chainLightningTint,
            },
        ],
    };
}
