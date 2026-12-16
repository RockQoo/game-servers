using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 기술 통지(<c>Z2CSkillNotify</c>). 전투 표시(F4)와 달리 늘 켜져 있다: 피할 수 있게 알리는 것이 이 통지의 뜻이다.
/// 시전 예고가 다 차는 순간, 투사체가 닿는 순간이 서버 판정 시각이다. 조준은 시전 시작 때 서버가 정한 것이다.
/// </summary>
public partial class SkillEffects : Node3D
{
    // 미터. 전투 표시(0.06)보다 위
    private const float Lift = 0.08f;
    // 미터
    private const float ProjectileHeight = 1.0f;
    private const Int32 Segments = 40;
    private const float ProjectileRadius = 0.18f;
    private const float ProjectileDiameter = 0.36f;
    private static readonly Color s_projectileColor = new(0.55f, 0.75f, 1.00f);
    private static readonly Color s_projectileEmission = new(0.40f, 0.65f, 1.00f);
    private const float ProjectileEmissionEnergy = 2.5f;
    // 0 초짜리 시전·투사체도 한 프레임은 보이게
    private const double MinShowSeconds = 0.05;
    private const double CastLingerSeconds = 0.15;
    // 단일 대상 기술은 대상 발밑에 이 반지름 원
    private const float SingleTargetRadius = 1.2f;
    // AngleDeg 는 부채꼴 전체 각이라 x PI / 360 이 반각 라디안이다
    private const float FullTurnDegrees = 360f;

    private static readonly Color s_areaColor = new(1.00f, 0.20f, 0.10f, 0.28f);
    private static readonly Color s_fillColor = new(1.00f, 0.35f, 0.10f, 0.50f);

    private readonly float _scale;
    private readonly ImmediateMesh _mesh = new();
    // 시전자마다 하나
    private readonly Dictionary<Int64, Telegraph> _casts = [];
    private readonly List<Projectile> _projectiles = [];
    private readonly SphereMesh _sphere = new() { Radius = ProjectileRadius, Height = ProjectileDiameter };
    private readonly StandardMaterial3D _glow = new()
    {
        AlbedoColor = s_projectileColor,
        EmissionEnabled = true,
        Emission = s_projectileEmission,
        EmissionEnergyMultiplier = ProjectileEmissionEnergy,
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
    };
    private double _now;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    public SkillEffects(float scale)
    {
        _scale = scale;
        AddChild(new MeshInstance3D
        {
            Mesh = _mesh,
            MaterialOverride = new StandardMaterial3D
            {
                VertexColorUseAsAlbedo = true,
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
                CullMode = BaseMaterial3D.CullModeEnum.Disabled,
            },
        });
    }

    public Int32 CastCount => _casts.Count;

    public void ShowCast(Int64 caster, SkillSpec spec, (float X, float Y) casterAt, (float X, float Y) aimAt,
        double seconds)
    {
        _casts[caster] = new Telegraph(spec, casterAt, aimAt, _now, Math.Max(seconds, MinShowSeconds));
    }

    public void CancelCast(Int64 caster) => _casts.Remove(caster);

    /// <param name="target">대상의 지금 화면 위치(null 이면 <paramref name="to"/> 고정).</param>
    public void ShowProjectile(Vector3 from, Vector3 to, Func<Vector3?> target, double seconds)
    {
        var node = new MeshInstance3D { Mesh = _sphere, MaterialOverride = _glow };
        AddChild(node);
        node.Position = from + new Vector3(0, ProjectileHeight, 0);
        _projectiles.Add(new Projectile(node, from, to, target, _now, Math.Max(seconds, MinShowSeconds)));
    }

    public override void _Process(double delta)
    {
        _now += delta;

        foreach (var projectile in _projectiles.ToArray())
        {
            var t = (_now - projectile.At) / projectile.Seconds;
            if (t >= 1)
            {
                projectile.Node.QueueFree();
                _projectiles.Remove(projectile);
                continue;
            }

            var end = projectile.Target() ?? projectile.To;
            projectile.Node.Position = projectile.From.Lerp(end, (float)t) + new Vector3(0, ProjectileHeight, 0);
        }

        // 판정 시각 뒤에도 조금 더 둔다: 결과 통지와 겹쳐 보이게.
        foreach (var (caster, cast) in _casts.ToArray())
        {
            if (_now - cast.At > cast.Seconds + CastLingerSeconds)
            {
                _casts.Remove(caster);
            }
        }

        _mesh.ClearSurfaces();
        if (_casts.Count == 0)
        {
            return;
        }

        _mesh.SurfaceBegin(Mesh.PrimitiveType.Triangles);
        foreach (var cast in _casts.Values)
        {
            var progress = (float)Math.Clamp((_now - cast.At) / cast.Seconds, 0, 1);
            DrawShape(cast, 1f, s_areaColor);
            DrawShape(cast, progress, s_fillColor);
        }

        _mesh.SurfaceEnd();
    }

    // fraction: 원·부채꼴은 반지름, 직선은 길이 비율.
    private void DrawShape(Telegraph cast, float fraction, Color color)
    {
        if (fraction <= 0f)
        {
            return;
        }

        var spec = cast.Spec;
        var (dirX, dirY) = Direction(cast.CasterAt, cast.AimAt);
        switch (spec.Shape)
        {
            case SkillShape.Single:
                Disc(cast.AimAt, SingleTargetRadius * fraction, color);
                break;
            case SkillShape.Circle:
                Disc(spec.IsOriginTarget ? cast.AimAt : cast.CasterAt, spec.Size * fraction, color);
                break;
            case SkillShape.Fan:
                Fan(cast.CasterAt, dirX, dirY, spec.Size * fraction, spec.AngleDeg * MathF.PI / FullTurnDegrees, color);
                break;
            case SkillShape.Line:
                Strip(cast.CasterAt, dirX, dirY, spec.Size * fraction, spec.Width / 2, color);
                break;
            case SkillShape.Chain:
                // 첫 대상을 찾는 앞쪽 부채꼴만 그린다(튀는 길은 맞은 결과로 보인다).
                Fan(cast.CasterAt, dirX, dirY, spec.Range * fraction, spec.AngleDeg * MathF.PI / FullTurnDegrees,
                    color);
                break;
        }
    }

    private static (float X, float Y) Direction((float X, float Y) from, (float X, float Y) to)
    {
        var dx = to.X - from.X;
        var dy = to.Y - from.Y;
        var length = MathF.Sqrt((dx * dx) + (dy * dy));
        return length > 0f ? (dx / length, dy / length) : (1f, 0f);
    }

    private void Disc((float X, float Y) center, float radius, Color color)
    {
        for (var i = 0; i < Segments; i++)
        {
            var a0 = MathF.Tau * i / Segments;
            var a1 = MathF.Tau * (i + 1) / Segments;
            Triangle(center, (center.X + (MathF.Cos(a0) * radius), center.Y + (MathF.Sin(a0) * radius)),
                     (center.X + (MathF.Cos(a1) * radius), center.Y + (MathF.Sin(a1) * radius)), color);
        }
    }

    private void Fan((float X, float Y) apex, float dirX, float dirY, float radius, float halfAngle, Color color)
    {
        var baseAngle = MathF.Atan2(dirY, dirX);
        var steps = Math.Max(4, (Int32)(Segments * halfAngle / MathF.PI));
        for (var i = 0; i < steps; i++)
        {
            var a0 = baseAngle - halfAngle + (2 * halfAngle * i / steps);
            var a1 = baseAngle - halfAngle + (2 * halfAngle * (i + 1) / steps);
            Triangle(apex, (apex.X + (MathF.Cos(a0) * radius), apex.Y + (MathF.Sin(a0) * radius)),
                     (apex.X + (MathF.Cos(a1) * radius), apex.Y + (MathF.Sin(a1) * radius)), color);
        }
    }

    private void Strip((float X, float Y) start, float dirX, float dirY, float length, float halfWidth, Color color)
    {
        var (sideX, sideY) = (-dirY * halfWidth, dirX * halfWidth);
        var (endX, endY) = (start.X + (dirX * length), start.Y + (dirY * length));
        (float X, float Y) a = (start.X + sideX, start.Y + sideY);
        (float X, float Y) b = (endX + sideX, endY + sideY);
        (float X, float Y) c = (endX - sideX, endY - sideY);
        (float X, float Y) d = (start.X - sideX, start.Y - sideY);
        Triangle(a, b, c, color);
        Triangle(a, c, d, color);
    }

    private void Triangle((float X, float Y) a, (float X, float Y) b, (float X, float Y) c, Color color)
    {
        foreach (var p in new[] { a, b, c })
        {
            _mesh.SurfaceSetColor(color);
            _mesh.SurfaceAddVertex(new Vector3(p.X * _scale, Lift, -p.Y * _scale));
        }
    }

    private sealed record Telegraph(SkillSpec Spec, (float X, float Y) CasterAt, (float X, float Y) AimAt, double At,
        double Seconds);

    private sealed record Projectile(MeshInstance3D Node, Vector3 From, Vector3 To, Func<Vector3?> Target, double At,
        double Seconds);
}
