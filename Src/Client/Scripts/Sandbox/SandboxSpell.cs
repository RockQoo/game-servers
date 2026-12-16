using GameClient.Game.Fx;
using Godot;

namespace GameClient.Sandbox;

/// <summary>떼는 순간 고정한 조준 하나. 판정(<see cref="SandboxJudge"/>)과 범위 표시가 같은 모양을 쓴다.</summary>
public readonly record struct SandboxCast(SandboxSkill Skill, Vector3 Origin, Vector3 Direction, Vector3 Center)
{
    private const float MinLengthSquared = 0.0001f;

    public static SandboxCast Aim(SandboxSkill skill, Vector3 from, Vector3 fallbackForward, Vector3 aimPoint)
    {
        var toAim = aimPoint - from;
        toAim.Y = 0;
        var direction = toAim.LengthSquared() > MinLengthSquared ? toAim.Normalized() : fallbackForward;
        var center = from + (direction * Math.Min(toAim.Length(), skill.CastRange));
        return new SandboxCast(skill, from, direction, center);
    }

    public bool Contains(Vector3 targetAt, float targetRadius)
    {
        switch (Skill.Area)
        {
            case SandboxArea.Circle:
                var fromCenter = targetAt - Center;
                fromCenter.Y = 0;
                return fromCenter.Length() <= Skill.AreaRadius + targetRadius;
            case SandboxArea.Cone:
                var toTarget = targetAt - Origin;
                toTarget.Y = 0;
                return toTarget.Length() - targetRadius <= Skill.Range
                    && (toTarget.LengthSquared() < MinLengthSquared
                        || Mathf.RadToDeg(Direction.AngleTo(toTarget.Normalized())) <= Skill.ArcDegrees / 2f);
            case SandboxArea.Line:
                var offset = targetAt - Origin;
                offset.Y = 0;
                var along = offset.Dot(Direction);
                return along >= -targetRadius && along <= Skill.Range + targetRadius
                    && (offset - (Direction * along)).Length() <= (Skill.AreaWidth / 2f) + targetRadius;
            default:
                return false;
        }
    }
}

/// <summary>
/// 바닥 범위 표시. 조준 중에는 마우스를 따라가고, 고정하면 안쪽이 터질 때까지 차오른다(언제 터지는지 보이게).
/// 보이기만 한다: 맞았는지는 판정이 정한다.
/// </summary>
public sealed partial class SandboxIndicator : Node3D
{
    private const float Lift = 0.03f;
    // 범위 표시 불투명도: 바깥(조준 중), 바깥(고정 뒤), 테두리, 차오르는 안쪽
    private const float OuterAlpha = 0.2f;
    private const float LockedOuterAlpha = 0.3f;
    private const float EdgeAlpha = 0.85f;
    private const float FillAlpha = 0.45f;
    // 테두리 띠 두께(m)
    private const float EdgeWidthMeters = 0.08f;
    // 0 으로 두면 안 보이거나 나누기가 되지 않아 아주 작은 값부터
    private const double MinLockSeconds = 0.01;
    private const float MinFillScale = 0.01f;

    private readonly SandboxSkill _skill;
    private readonly Node3D _fill;
    private readonly StandardMaterial3D _outerMaterial;
    private double _total = -1;
    private double _elapsed;
    private Action? _onDone;

    public SandboxIndicator(SandboxSkill skill)
    {
        _skill = skill;
        _outerMaterial = SpellVfx.Glow(skill.Tint, OuterAlpha);
        var (area, edge) = Meshes(skill);
        AddChild(new MeshInstance3D
        {
            Mesh = area,
            MaterialOverride = _outerMaterial,
            CastShadow = GeometryInstance3D.ShadowCastingSetting.Off
        });
        if (edge is not null)
        {
            AddChild(new MeshInstance3D
            {
                Mesh = edge,
                MaterialOverride = SpellVfx.Glow(skill.Tint, EdgeAlpha),
                CastShadow = GeometryInstance3D.ShadowCastingSetting.Off
            });
        }

        _fill = new MeshInstance3D
        {
            Mesh = area,
            MaterialOverride = SpellVfx.Glow(skill.Tint, FillAlpha),
            CastShadow = GeometryInstance3D.ShadowCastingSetting.Off,
            Visible = false
        };
        AddChild(_fill);
    }

    public void Place(SandboxCast cast)
    {
        Position = (_skill.Area == SandboxArea.Circle ? cast.Center : cast.Origin) + new Vector3(0, Lift, 0);
        Rotation = new Vector3(0, SandboxActor.FacingOf(cast.Direction), 0);
    }

    /// <summary>자리를 고정하고 seconds 동안 채운 뒤 onDone 을 부르고 사라진다.</summary>
    public void Lock(double seconds, Action onDone)
    {
        _total = Math.Max(MinLockSeconds, seconds);
        _elapsed = 0;
        _onDone = onDone;
        _fill.Visible = true;
        _outerMaterial.AlbedoColor = _outerMaterial.AlbedoColor with { A = LockedOuterAlpha };
        SetFill(0);
    }

    public override void _Process(double delta)
    {
        if (_total < 0)
        {
            return;
        }

        _elapsed += delta;
        SetFill((float)Math.Min(1, _elapsed / _total));
        if (_elapsed >= _total)
        {
            _onDone?.Invoke();
            QueueFree();
        }
    }

    private void SetFill(float t) =>
        _fill.Scale = _skill.Area == SandboxArea.Line ? new Vector3(Math.Max(t, MinFillScale), 1, 1)
            : new Vector3(Math.Max(t, MinFillScale), 1, Math.Max(t, MinFillScale));

    private static (Mesh Area, Mesh? Edge) Meshes(SandboxSkill skill) => skill.Area switch
    {
        SandboxArea.Circle => (SpellVfx.Sector(0, skill.AreaRadius, SpellVfx.FullCircleDegrees),
            SpellVfx.Sector(skill.AreaRadius - EdgeWidthMeters, skill.AreaRadius, SpellVfx.FullCircleDegrees)),
        SandboxArea.Cone => (SpellVfx.Sector(0, skill.Range, skill.ArcDegrees),
            SpellVfx.Sector(skill.Range - EdgeWidthMeters, skill.Range, skill.ArcDegrees)),
        _ => (SpellVfx.Strip(skill.Range, skill.AreaWidth), null),
    };
}
