using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 전투 표시(F4): 존 경계 너머 공격이 "맞는 거리였나, 서버는 어디서 맞았다고 봤나"를 눈으로 맞춰 본다.
/// 흰 선 = 화면의 두 캐릭터, 초록 = 서버가 판정에 쓴 두 위치(경계 너머 대상이면 고스트 위치). 어긋난 만큼이 화면과 서버의 차이다.
/// 사거리 원은 기본 공격만이다(다른 존 대상은 서버가 <see cref="Skills.GhostRangeSlack"/>를 더 준다).
/// </summary>
public partial class CombatOverlay : Node3D
{
    private const double Life = 0.8;
    private const double ProjectileTime = 0.2;
    // 서버 단위
    private const float LineWidth = 0.35f;
    private const float MarkerSize = 0.9f;
    // 미터. 시야 격자(0.02)보다 위
    private const float Lift = 0.06f;
    // 화면 선은 서버 선보다 조금 옅게
    private const float ClientLineFade = 0.8f;
    private const float ProjectileMarkerScale = 1.4f;
    private const float RejectCrossScale = 1.5f;
    private const float MinLineLengthSquared = 1e-8f;

    private static readonly Color s_meleeColor = new(1.00f, 0.60f, 0.20f, 0.55f);
    private static readonly Color s_rangedColor = new(0.35f, 0.80f, 1.00f, 0.45f);
    private static readonly Color s_clientColor = new(1.00f, 1.00f, 1.00f, 0.85f);
    private static readonly Color s_serverColor = new(0.25f, 0.90f, 0.40f, 0.95f);
    private static readonly Color s_rejectColor = new(1.00f, 0.25f, 0.25f, 0.95f);

    private readonly float _scale;
    private readonly ImmediateMesh _mesh = new();
    private readonly Node3D _rings = new();
    private readonly List<Effect> _effects = [];
    private double _now;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    public CombatOverlay(float scale, ClassSpec myClass)
    {
        _scale = scale;
        AddChild(new MeshInstance3D { Mesh = _mesh, MaterialOverride = VertexColored() });
        AddChild(_rings);
        _rings.AddChild(new MeshInstance3D
        {
            Mesh = Ring(myClass.BasicAttack.Range),
            MaterialOverride = Flat(myClass.BasicAttack.IsProjectile ? s_rangedColor : s_meleeColor),
        });
    }

    public void Follow(Vector3 me) => _rings.Position = new Vector3(me.X, Lift, me.Z);

    /// <summary><paramref name="viewFrom"/>·<paramref name="viewTo"/>는 화면 위치(모르면 null), <paramref name="server"/>는 서버
    /// 좌표.</summary>
    public void ShowAttack(Vector3? viewFrom, Vector3? viewTo, ((float X, float Y) From, (float X, float Y) To)? server,
        bool isProjectile)
    {
        _effects.Add(new Effect(_now, viewFrom, viewTo, server is { } s ? (ToWorld(s.From), ToWorld(s.To)) : null,
            isProjectile, false));
    }

    public void ShowRejected(Vector3 from, Vector3 to)
    {
        _effects.Add(new Effect(_now, from, to, null, false, true));
    }

    public override void _Process(double delta)
    {
        _now += delta;
        _effects.RemoveAll(effect => _now - effect.At > Life);

        _mesh.ClearSurfaces();
        if (_effects.Count == 0)
        {
            return;
        }

        _mesh.SurfaceBegin(Mesh.PrimitiveType.Triangles);
        foreach (var effect in _effects)
        {
            var age = _now - effect.At;
            var fade = (float)(1 - (age / Life));
            if (effect.IsRejected)
            {
                if (effect.ViewFrom is { } from && effect.ViewTo is { } to)
                {
                    Line(from, to, Faded(s_rejectColor, fade));
                    Cross(to, Faded(s_rejectColor, fade));
                }

                continue;
            }

            if (effect.ViewFrom is { } a && effect.ViewTo is { } b)
            {
                Line(a, b, Faded(s_clientColor, fade * ClientLineFade));
                if (effect.IsProjectile && age < ProjectileTime)
                {
                    Square(a.Lerp(b, (float)(age / ProjectileTime)), MarkerSize * ProjectileMarkerScale,
                        Faded(s_clientColor, 1));
                }
            }

            if (effect.Server is { } server)
            {
                Line(server.From, server.To, Faded(s_serverColor, fade));
                Square(server.From, MarkerSize, Faded(s_serverColor, fade));
                Square(server.To, MarkerSize, Faded(s_serverColor, fade));
            }
        }

        _mesh.SurfaceEnd();
    }

    private Vector3 ToWorld((float X, float Y) p) => new(p.X * _scale, 0, -p.Y * _scale);

    private static Color Faded(Color color, float fade) =>
        new(color.R, color.G, color.B, color.A * Mathf.Clamp(fade, 0, 1));

    private void Line(Vector3 from, Vector3 to, Color color)
    {
        var along = new Vector3(to.X - from.X, 0, to.Z - from.Z);
        if (along.LengthSquared() < MinLineLengthSquared)
        {
            return;
        }

        var side = new Vector3(-along.Z, 0, along.X).Normalized() * (LineWidth * _scale / 2);
        Quad(from + side, to + side, to - side, from - side, color);
    }

    private void Square(Vector3 center, float size, Color color)
    {
        var h = size * _scale / 2;
        Quad(center + new Vector3(-h, 0, -h), center + new Vector3(h, 0, -h), center + new Vector3(h, 0, h),
            center + new Vector3(-h, 0, h), color);
    }

    private void Cross(Vector3 center, Color color)
    {
        var h = MarkerSize * RejectCrossScale * _scale;
        Line(center + new Vector3(-h, 0, -h), center + new Vector3(h, 0, h), color);
        Line(center + new Vector3(-h, 0, h), center + new Vector3(h, 0, -h), color);
    }

    private void Quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, Color color)
    {
        var lift = new Vector3(0, Lift, 0);
        foreach (var vertex in new[] { a, b, c, a, c, d })
        {
            _mesh.SurfaceSetColor(color);
            _mesh.SurfaceAddVertex(new Vector3(vertex.X, 0, vertex.Z) + lift);
        }
    }

    // radius 는 서버 단위.
    private ArrayMesh Ring(float radius)
    {
        const Int32 Segments = 72;
        var inner = (radius - (LineWidth / 2)) * _scale;
        var outer = (radius + (LineWidth / 2)) * _scale;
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
        arrays.Resize((Int32)Mesh.ArrayType.Max);
        arrays[(Int32)Mesh.ArrayType.Vertex] = vertices.ToArray();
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

    private sealed record Effect(double At, Vector3? ViewFrom, Vector3? ViewTo, (Vector3 From, Vector3 To)? Server,
        bool IsProjectile, bool IsRejected);
}
