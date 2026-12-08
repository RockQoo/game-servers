using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 기술 통지(<c>Z2CSkillNotify</c>). 전투 표시(F4)와 달리 늘 켜져 있다: 피할 수 있게 알리는 것이 이 통지의 뜻이다.
/// 시전 예고가 다 차는 순간, 투사체가 닿는 순간이 서버 판정 시각이다. 조준은 시전 시작 때 서버가 정한 것이다.
/// </summary>
public partial class SkillEffects : Node3D
{
    private const float Lift = 0.08f;               // 미터. 전투 표시(0.06)보다 위
    private const float ProjectileHeight = 1.0f;    // 미터
    private const int Segments = 40;

    private static readonly Color AreaColor = new(1.00f, 0.20f, 0.10f, 0.28f);
    private static readonly Color FillColor = new(1.00f, 0.35f, 0.10f, 0.50f);

    private readonly float scale_;
    private readonly ImmediateMesh mesh_ = new();
    private readonly Dictionary<long, Telegraph> casts_ = [];   // 시전자마다 하나
    private readonly List<Projectile> projectiles_ = [];
    private readonly SphereMesh sphere_ = new() { Radius = 0.18f, Height = 0.36f };
    private readonly StandardMaterial3D glow_ = new()
    {
        AlbedoColor = new Color(0.55f, 0.75f, 1.00f),
        EmissionEnabled = true,
        Emission = new Color(0.40f, 0.65f, 1.00f),
        EmissionEnergyMultiplier = 2.5f,
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
    };
    private double now_;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    public SkillEffects(float scale)
    {
        scale_ = scale;
        AddChild(new MeshInstance3D
        {
            Mesh = mesh_,
            MaterialOverride = new StandardMaterial3D
            {
                VertexColorUseAsAlbedo = true,
                ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
                Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
                CullMode = BaseMaterial3D.CullModeEnum.Disabled,
            },
        });
    }

    public int CastCount => casts_.Count;

    public void ShowCast(long caster, SkillSpec spec, (float X, float Y) casterAt, (float X, float Y) aimAt, double seconds)
    {
        casts_[caster] = new Telegraph(spec, casterAt, aimAt, now_, Math.Max(seconds, 0.05));
    }

    public void CancelCast(long caster) => casts_.Remove(caster);

    /// <param name="target">대상의 지금 화면 위치(null 이면 <paramref name="to"/> 고정).</param>
    public void ShowProjectile(Vector3 from, Vector3 to, Func<Vector3?> target, double seconds)
    {
        var node = new MeshInstance3D { Mesh = sphere_, MaterialOverride = glow_ };
        AddChild(node);
        node.Position = from + new Vector3(0, ProjectileHeight, 0);
        projectiles_.Add(new Projectile(node, from, to, target, now_, Math.Max(seconds, 0.05)));
    }

    public override void _Process(double delta)
    {
        now_ += delta;

        foreach (var projectile in projectiles_.ToArray())
        {
            var t = (now_ - projectile.At) / projectile.Seconds;
            if (t >= 1)
            {
                projectile.Node.QueueFree();
                projectiles_.Remove(projectile);
                continue;
            }

            var end = projectile.Target() ?? projectile.To;
            projectile.Node.Position = projectile.From.Lerp(end, (float)t) + new Vector3(0, ProjectileHeight, 0);
        }

        // 판정 시각 뒤에도 조금 더 둔다: 결과 통지와 겹쳐 보이게.
        foreach (var (caster, cast) in casts_.ToArray())
        {
            if (now_ - cast.At > cast.Seconds + 0.15)
            {
                casts_.Remove(caster);
            }
        }

        mesh_.ClearSurfaces();
        if (casts_.Count == 0)
        {
            return;
        }

        mesh_.SurfaceBegin(Mesh.PrimitiveType.Triangles);
        foreach (var cast in casts_.Values)
        {
            var progress = (float)Math.Clamp((now_ - cast.At) / cast.Seconds, 0, 1);
            DrawShape(cast, 1f, AreaColor);
            DrawShape(cast, progress, FillColor);
        }

        mesh_.SurfaceEnd();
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
                Disc(cast.AimAt, 1.2f * fraction, color);
                break;
            case SkillShape.Circle:
                Disc(spec.OriginTarget ? cast.AimAt : cast.CasterAt, spec.Size * fraction, color);
                break;
            case SkillShape.Fan:
                Fan(cast.CasterAt, dirX, dirY, spec.Size * fraction, spec.AngleDeg * MathF.PI / 360f, color);
                break;
            case SkillShape.Line:
                Strip(cast.CasterAt, dirX, dirY, spec.Size * fraction, spec.Width / 2, color);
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
        var steps = Math.Max(4, (int)(Segments * halfAngle / MathF.PI));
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
            mesh_.SurfaceSetColor(color);
            mesh_.SurfaceAddVertex(new Vector3(p.X * scale_, Lift, -p.Y * scale_));
        }
    }

    private sealed record Telegraph(SkillSpec Spec, (float X, float Y) CasterAt, (float X, float Y) AimAt, double At, double Seconds);

    private sealed record Projectile(MeshInstance3D Node, Vector3 From, Vector3 To, Func<Vector3?> Target, double At, double Seconds);
}
