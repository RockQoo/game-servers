using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 전투를 바닥에 그린다(F4로 켜고 끔). 존 경계 너머 공격이 "맞는 거리였나, 서버는 어디서 맞았다고 봤나"를 눈으로 맞춰 본다.
///
/// <para>
/// 그리는 것:
/// ① 내 사거리 원 -- 내 직업의 기본 공격(키 1, 근거리 주황·투사체 하늘). 범위 기술의 모양은 시전 예고(<see cref="SkillEffects"/>)가 그린다. 다른 존 대상은 서버가 여유(<see cref="Skills.GhostRangeSlack"/>)를 더 준다.
/// ② 공격 한 번 -- 흰 선은 화면에 보이는 두 캐릭터 사이, 초록 선과 네모는 서버가 사거리 판정에 쓴 두 위치(<c>Z2CAttackNotify</c>
/// 뒤 16바이트). 둘이 어긋난 만큼이 화면과 서버의 차이다(경계 너머 대상이면 서버의 고스트 위치). 투사체는 흰 선 위로 점이 날아간다.
/// ③ 거절 -- 대상까지 빨간 선과 대상 위 X.
/// 선은 <see cref="Life"/>초 동안 옅어지다 사라진다.
/// </para>
/// </summary>
public partial class CombatOverlay : Node3D
{
    private const double Life = 0.8;
    private const double ProjectileTime = 0.2;
    private const float LineWidth = 0.35f;   // 서버 단위
    private const float MarkerSize = 0.9f;
    private const float Lift = 0.06f;        // 바닥 위 높이(미터). 시야 격자(0.02)보다 위

    private static readonly Color MeleeColor = new(1.00f, 0.60f, 0.20f, 0.55f);
    private static readonly Color RangedColor = new(0.35f, 0.80f, 1.00f, 0.45f);
    private static readonly Color ClientColor = new(1.00f, 1.00f, 1.00f, 0.85f);
    private static readonly Color ServerColor = new(0.25f, 0.90f, 0.40f, 0.95f);
    private static readonly Color RejectColor = new(1.00f, 0.25f, 0.25f, 0.95f);

    private readonly float scale_;
    private readonly ImmediateMesh mesh_ = new();
    private readonly Node3D rings_ = new();
    private readonly List<Effect> effects_ = [];
    private double now_;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    /// <param name="myClass">내 직업. 그 기본 공격(첫 기술)의 사거리만 원으로 그린다.</param>
    public CombatOverlay(float scale, ClassSpec myClass)
    {
        scale_ = scale;
        AddChild(new MeshInstance3D { Mesh = mesh_, MaterialOverride = VertexColored() });
        AddChild(rings_);
        rings_.AddChild(new MeshInstance3D
        {
            Mesh = Ring(myClass.BasicAttack.Range),
            MaterialOverride = Flat(myClass.BasicAttack.IsProjectile ? RangedColor : MeleeColor),
        });
    }

    /// <summary>내 발밑(월드 좌표)에 사거리 원을 둔다.</summary>
    public void Follow(Vector3 me) => rings_.Position = new Vector3(me.X, Lift, me.Z);

    /// <summary>
    /// 공격 한 번. <paramref name="viewFrom"/>·<paramref name="viewTo"/>는 화면의 두 캐릭터 위치(모르면 null),
    /// <paramref name="server"/>는 서버가 판정에 쓴 두 위치(서버 좌표, 옛 서버면 null).
    /// </summary>
    public void ShowAttack(Vector3? viewFrom, Vector3? viewTo, ((float X, float Y) From, (float X, float Y) To)? server, bool projectile)
    {
        effects_.Add(new Effect(now_, viewFrom, viewTo, server is { } s ? (ToWorld(s.From), ToWorld(s.To)) : null, projectile, false));
    }

    /// <summary>서버가 거절했다. 대상까지 빨간 선과 X.</summary>
    public void ShowRejected(Vector3 from, Vector3 to)
    {
        effects_.Add(new Effect(now_, from, to, null, false, true));
    }

    public override void _Process(double delta)
    {
        now_ += delta;
        effects_.RemoveAll(effect => now_ - effect.At > Life);

        mesh_.ClearSurfaces();
        if (effects_.Count == 0)
        {
            return;
        }

        mesh_.SurfaceBegin(Mesh.PrimitiveType.Triangles);
        foreach (var effect in effects_)
        {
            var age = now_ - effect.At;
            var fade = (float)(1 - (age / Life));
            if (effect.Rejected)
            {
                if (effect.ViewFrom is { } from && effect.ViewTo is { } to)
                {
                    Line(from, to, Faded(RejectColor, fade));
                    Cross(to, Faded(RejectColor, fade));
                }

                continue;
            }

            if (effect.ViewFrom is { } a && effect.ViewTo is { } b)
            {
                Line(a, b, Faded(ClientColor, fade * 0.8f));
                if (effect.Projectile && age < ProjectileTime)
                {
                    Square(a.Lerp(b, (float)(age / ProjectileTime)), MarkerSize * 1.4f, Faded(ClientColor, 1));
                }
            }

            if (effect.Server is { } server)
            {
                Line(server.From, server.To, Faded(ServerColor, fade));
                Square(server.From, MarkerSize, Faded(ServerColor, fade));
                Square(server.To, MarkerSize, Faded(ServerColor, fade));
            }
        }

        mesh_.SurfaceEnd();
    }

    private Vector3 ToWorld((float X, float Y) p) => new(p.X * scale_, 0, -p.Y * scale_);

    private static Color Faded(Color color, float fade) => new(color.R, color.G, color.B, color.A * Mathf.Clamp(fade, 0, 1));

    // 바닥에 놓인 굵은 선(사각형 하나 = 삼각형 둘).
    private void Line(Vector3 from, Vector3 to, Color color)
    {
        var along = new Vector3(to.X - from.X, 0, to.Z - from.Z);
        if (along.LengthSquared() < 1e-8f)
        {
            return;
        }

        var side = new Vector3(-along.Z, 0, along.X).Normalized() * (LineWidth * scale_ / 2);
        Quad(from + side, to + side, to - side, from - side, color);
    }

    private void Square(Vector3 center, float size, Color color)
    {
        var h = size * scale_ / 2;
        Quad(center + new Vector3(-h, 0, -h), center + new Vector3(h, 0, -h), center + new Vector3(h, 0, h), center + new Vector3(-h, 0, h), color);
    }

    private void Cross(Vector3 center, Color color)
    {
        var h = MarkerSize * 1.5f * scale_;
        Line(center + new Vector3(-h, 0, -h), center + new Vector3(h, 0, h), color);
        Line(center + new Vector3(-h, 0, h), center + new Vector3(h, 0, -h), color);
    }

    private void Quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, Color color)
    {
        var lift = new Vector3(0, Lift, 0);
        foreach (var vertex in new[] { a, b, c, a, c, d })
        {
            mesh_.SurfaceSetColor(color);
            mesh_.SurfaceAddVertex(new Vector3(vertex.X, 0, vertex.Z) + lift);
        }
    }

    // 반지름 radius(서버 단위)의 고리. 굵기는 선과 같다.
    private ArrayMesh Ring(float radius)
    {
        const int Segments = 72;
        var inner = (radius - (LineWidth / 2)) * scale_;
        var outer = (radius + (LineWidth / 2)) * scale_;
        List<Vector3> vertices = [];
        for (var i = 0; i < Segments; i++)
        {
            var a0 = Mathf.Tau * i / Segments;
            var a1 = Mathf.Tau * (i + 1) / Segments;
            var i0 = new Vector3(Mathf.Cos(a0) * inner, 0, Mathf.Sin(a0) * inner);
            var o0 = new Vector3(Mathf.Cos(a0) * outer, 0, Mathf.Sin(a0) * outer);
            var i1 = new Vector3(Mathf.Cos(a1) * inner, 0, Mathf.Sin(a1) * inner);
            var o1 = new Vector3(Mathf.Cos(a1) * outer, 0, Mathf.Sin(a1) * outer);
            vertices.AddRange([i0, o0, o1, i0, o1, i1]);
        }

        var arrays = new Godot.Collections.Array();
        arrays.Resize((int)Mesh.ArrayType.Max);
        arrays[(int)Mesh.ArrayType.Vertex] = vertices.ToArray();
        var mesh = new ArrayMesh();
        mesh.AddSurfaceFromArrays(Mesh.PrimitiveType.Triangles, arrays);
        return mesh;
    }

    private static StandardMaterial3D Flat(Color color) => new()
    {
        AlbedoColor = color,
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
        Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
        CullMode = BaseMaterial3D.CullModeEnum.Disabled,
    };

    private static StandardMaterial3D VertexColored() => new()
    {
        VertexColorUseAsAlbedo = true,
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
        Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
        CullMode = BaseMaterial3D.CullModeEnum.Disabled,
    };

    private sealed record Effect(double At, Vector3? ViewFrom, Vector3? ViewTo, (Vector3 From, Vector3 To)? Server, bool Projectile, bool Rejected);
}
