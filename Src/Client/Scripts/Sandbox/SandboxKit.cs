using Godot;

namespace GameClient.Sandbox;

/// <summary>직업 하나의 모델·클립·기술 묶음. Tab 으로 바꾼다.</summary>
public sealed class SandboxKit
{
    /// <summary>투사체 모델 이름 대신 쓰면 빛나는 구를 날린다(마법 화살).</summary>
    public const string Bolt = "bolt";

    // Spell cast 는 손이 거의 움직이지 않는 자세라(Godot 에서 잰 손 위치 변화 1cm 안) 자세가 잡힌 직후를 발사로 본다.
    private const float CastAt = 0.12f;
    private static readonly Color s_blinkTint = new(0.75f, 0.6f, 1f);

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
                Name = "마법 화살", Clip = "attack", HitTimes = [CastAt], Range = 14f, Damage = 12,
                RecoverAfterLastHit = 0.1f,
                Projectile = Bolt, ProjectileSpeed = 22f, ProjectileWidth = 0.35f, HitStop = 0.03f, Shake = 0.03f,
                Tint = new Color(0.55f, 0.75f, 1f),
            },
        ],
        Slots =
        [
            new()
            {
                Name = "화염구", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = 40, Cooldown = 3,
                Area = SandboxArea.Circle, CastRange = 12f, AreaRadius = 3f, Delay = 0.35, Knockback = 2f,
                HitStop = 0.08f, Shake = 0.12f,
            },
            new()
            {
                Name = "얼음 창", Clip = "attack", HitTimes = [CastAt], Range = 14f, Damage = 30, Cooldown = 4,
                Area = SandboxArea.Line, AreaWidth = 1.2f, Delay = 0.12, Knockback = 1f,
                Tint = new Color(0.5f, 0.85f, 1f),
            },
            new()
            {
                Name = "냉기 분사", Clip = "attack", HitTimes = [CastAt], Range = 6f, ArcDegrees = 70f, Damage = 25,
                Cooldown = 3,
                Area = SandboxArea.Cone, Delay = 0.1, Knockback = 1f, Tint = new Color(0.7f, 0.9f, 1f),
            },
            new()
            {
                Name = "운석", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = 90, Cooldown = 10,
                Area = SandboxArea.Circle, CastRange = 14f, AreaRadius = 4.5f, Channel = 1.5, Delay = 1.0,
                IsFalling = true,
                Knockback = 3f, HitStop = 0.12f, Shake = 0.25f, Tint = new Color(1f, 0.35f, 0.1f),
            },
            new()
            {
                Name = "점멸", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = 0, Cooldown = 3,
                Area = SandboxArea.Circle, CastRange = 8f, AreaRadius = 0.6f, IsBlink = true, Tint = s_blinkTint,
            },
            new()
            {
                Name = "끌어당기기", Clip = "attack", HitTimes = [CastAt], Range = 0f, Damage = 8, Cooldown = 6,
                Area = SandboxArea.Circle, CastRange = 10f, AreaRadius = 4f, Delay = 0.4, IsPulling = true,
                HitStop = 0.05f,
                Shake = 0.08f,
                Tint = new Color(0.65f, 0.35f, 1f),
            },
            new()
            {
                Name = "연쇄 번개", Clip = "attack", HitTimes = [CastAt], Range = 12f, ArcDegrees = 60f, Damage = 30,
                Cooldown = 5,
                IsChain = true, Count = 4, ChainRange = 5f, HitStop = 0.04f, Shake = 0.05f,
                Tint = new Color(0.75f, 0.85f, 1f),
            },
        ],
    };
}
