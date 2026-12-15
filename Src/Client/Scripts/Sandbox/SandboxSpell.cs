using Godot;

namespace GameClient.Sandbox;

/// <summary>떼는 순간 고정한 조준 하나. 판정(<see cref="SandboxJudge"/>)과 범위 표시가 같은 모양을 쓴다.</summary>
public readonly record struct SandboxCast(SandboxSkill Skill, Vector3 Origin, Vector3 Direction, Vector3 Center)
{
    public static SandboxCast Aim(SandboxSkill skill, Vector3 from, Vector3 fallbackForward, Vector3 aimPoint)
    {
        var toAim = aimPoint - from;
        toAim.Y = 0;
        var direction = toAim.LengthSquared() > 0.0001f ? toAim.Normalized() : fallbackForward;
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
                    && (toTarget.LengthSquared() < 0.0001f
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

    private readonly SandboxSkill _skill;
    private readonly Node3D _fill;
    private readonly StandardMaterial3D _outerMaterial;
    private double _total = -1;
    private double _elapsed;
    private Action? _onDone;

    public SandboxIndicator(SandboxSkill skill)
    {
        _skill = skill;
        _outerMaterial = SandboxVfx.Glow(skill.Tint, 0.2f);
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
                MaterialOverride = SandboxVfx.Glow(skill.Tint, 0.85f),
                CastShadow = GeometryInstance3D.ShadowCastingSetting.Off
            });
        }

        _fill = new MeshInstance3D
        {
            Mesh = area,
            MaterialOverride = SandboxVfx.Glow(skill.Tint, 0.45f),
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
        _total = Math.Max(0.01, seconds);
        _elapsed = 0;
        _onDone = onDone;
        _fill.Visible = true;
        _outerMaterial.AlbedoColor = _outerMaterial.AlbedoColor with { A = 0.3f };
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
        _fill.Scale = _skill.Area == SandboxArea.Line ? new Vector3(Math.Max(t, 0.01f), 1, 1)
            : new Vector3(Math.Max(t, 0.01f), 1, Math.Max(t, 0.01f));

    private static (Mesh Area, Mesh? Edge) Meshes(SandboxSkill skill) => skill.Area switch
    {
        SandboxArea.Circle => (SandboxVfx.Sector(0, skill.AreaRadius, 360f),
            SandboxVfx.Sector(skill.AreaRadius - 0.08f, skill.AreaRadius, 360f)),
        SandboxArea.Cone => (SandboxVfx.Sector(0, skill.Range, skill.ArcDegrees),
            SandboxVfx.Sector(skill.Range - 0.08f, skill.Range, skill.ArcDegrees)),
        _ => (SandboxVfx.Strip(skill.Range, skill.AreaWidth), null),
    };
}

/// <summary>마법 효과(도형 + 트윈). polyfork 에 VFX 가 없어 맞았는지 알아볼 만큼만 만든다.</summary>
public static class SandboxVfx
{
    public static StandardMaterial3D Glow(Color tint, float alpha) => new()
    {
        AlbedoColor = tint with { A = alpha },
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
        Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
        CullMode = BaseMaterial3D.CullModeEnum.Disabled,
        NoDepthTest = false,
    };

    /// <summary>바닥(XZ)의 부채꼴 띠. +X 가운데, arc 360 이면 고리(inner 0 이면 원판).</summary>
    public static ArrayMesh Sector(float inner, float outer, float arcDegrees)
    {
        var segments = Math.Max(8, (Int32)(arcDegrees / 6f));
        var half = Mathf.DegToRad(arcDegrees) / 2f;
        var vertices = new List<Vector3>();
        for (var i = 0; i < segments; i++)
        {
            var a0 = -half + (2 * half * i / segments);
            var a1 = -half + (2 * half * (i + 1) / segments);
            var o0 = new Vector3(Mathf.Cos(a0), 0, -Mathf.Sin(a0));
            var o1 = new Vector3(Mathf.Cos(a1), 0, -Mathf.Sin(a1));
            vertices.AddRange([o0 * inner, o0 * outer, o1 * outer, o0 * inner, o1 * outer, o1 * inner]);
        }

        // 원뿔(부채꼴)은 옆 변도 보이게 테두리에 넣는다.
        if (inner > 0 && arcDegrees < 360f)
        {
            foreach (var a in new[] { -half, half })
            {
                var along = new Vector3(Mathf.Cos(a), 0, -Mathf.Sin(a));
                var side = new Vector3(-along.Z, 0, along.X) * 0.04f;
                vertices.AddRange([-side, (along * outer) - side, (along * outer) + side, -side, (along * outer) + side,
                    side]);
            }
        }

        return Build(vertices);
    }

    /// <summary>+X 로 length, 폭 width 인 바닥 띠(원점이 시작).</summary>
    public static ArrayMesh Strip(float length, float width)
    {
        var w = width / 2f;
        return Build([new(0, 0, -w), new(length, 0, -w), new(length, 0, w), new(0, 0, -w), new(length, 0, w),
            new(0, 0, w)]);
    }

    public static MeshInstance3D Orb(Color tint, float radius) => new()
    {
        Mesh = new SphereMesh { Radius = radius, Height = radius * 2, RadialSegments = 12, Rings = 6 },
        MaterialOverride = Glow(tint.Lightened(0.3f), 0.95f),
        CastShadow = GeometryInstance3D.ShadowCastingSetting.Off,
    };

    /// <summary>from 에서 to 로 seconds 동안 나는 구(화염구·운석).</summary>
    public static void Fly(Node parent, Vector3 from, Vector3 to, double seconds, Color tint, float radius)
    {
        var orb = Orb(tint, radius);
        orb.Position = from;
        parent.AddChild(orb);
        var tween = orb.CreateTween();
        tween.TweenProperty(orb, "position", to, Math.Max(0.01, seconds)).SetEase(Tween.EaseType.In)
            .SetTrans(Tween.TransitionType.Quad);
        tween.TweenCallback(Callable.From(orb.QueueFree));
    }

    /// <summary>터짐: 둥근 구가 radius 까지 부풀며 사라지고 바닥 고리가 퍼진다.</summary>
    public static void Burst(Node parent, Vector3 at, float radius, Color tint, double seconds = 0.35)
    {
        var ball = Orb(tint, 1f);
        ball.Position = at + new Vector3(0, 0.3f, 0);
        ball.Scale = Vector3.One * 0.2f;
        parent.AddChild(ball);
        FadeOut(ball, Vector3.One * radius * 0.7f, seconds);

        var ring = new MeshInstance3D
        {
            Mesh = Sector(0.85f, 1f, 360f),
            MaterialOverride = Glow(tint, 0.9f),
            Position = at + new Vector3(0, 0.05f, 0),
            Scale = Vector3.One * 0.2f
        };
        parent.AddChild(ring);
        FadeOut(ring, new Vector3(radius, 1, radius), seconds * 1.3);
    }

    /// <summary>바닥 모양(얼음 창 띠·냉기 부채꼴)이 번쩍 빛나고 사라진다.</summary>
    public static void Flash(Node parent, Mesh shape, Vector3 at, float facing, Color tint, double seconds = 0.3)
    {
        var flash = new MeshInstance3D
        {
            Mesh = shape,
            MaterialOverride = Glow(tint.Lightened(0.4f), 0.85f),
            Position = at + new Vector3(0, 0.06f, 0),
            Rotation = new Vector3(0, facing, 0)
        };
        parent.AddChild(flash);
        FadeOut(flash, flash.Scale, seconds);
    }

    /// <summary>얼음 창: 길쭉한 결정이 앞으로 뻗었다 사라진다.</summary>
    public static void Spike(Node parent, Vector3 from, Vector3 direction, float length, Color tint)
    {
        var spike = new MeshInstance3D
        {
            Mesh = new PrismMesh { Size = new Vector3(0.35f, length, 0.35f) },
            MaterialOverride = Glow(tint.Lightened(0.3f), 0.9f),
            Position = from + (direction * length / 2f) + new Vector3(0, 0.8f, 0),
            // Y 로 긴 프리즘을 눕혀 끝이 앞(+X)을 보게
            Rotation = new Vector3(0, SandboxActor.FacingOf(direction), -Mathf.Pi / 2f),
            Scale = new Vector3(1, 0.05f, 1),
        };
        parent.AddChild(spike);
        var tween = spike.CreateTween();
        tween.TweenProperty(spike, "scale", Vector3.One, 0.1).SetEase(Tween.EaseType.Out);
        tween.TweenProperty(spike.MaterialOverride, "albedo_color:a", 0f, 0.3);
        tween.TweenCallback(Callable.From(spike.QueueFree));
    }

    /// <summary>번개 한 줄기: 꺾인 마디 여럿이 delay 뒤 나타나 깜빡이며 사라진다.</summary>
    public static void Lightning(Node parent, Vector3 from, Vector3 to, Color tint, double delay)
    {
        var bolt = new Node3D { Visible = false };
        parent.AddChild(bolt);
        var material = Glow(tint.Lightened(0.5f), 1f);
        const Int32 Joints = 7;
        var previous = from;
        for (var i = 1; i <= Joints; i++)
        {
            var point = from.Lerp(to, (float)i / Joints);
            if (i < Joints)
            {
                point += new Vector3((float)GD.RandRange(-0.35, 0.35), (float)GD.RandRange(-0.35, 0.35),
                    (float)GD.RandRange(-0.35, 0.35));
            }

            var segment = point - previous;
            var up = Mathf.Abs(segment.Normalized().Dot(Vector3.Up)) > 0.95f ? Vector3.Right : Vector3.Up;
            bolt.AddChild(new MeshInstance3D
            {
                Mesh = new BoxMesh { Size = new Vector3(0.07f, 0.07f, segment.Length()) },
                MaterialOverride = material,
                CastShadow = GeometryInstance3D.ShadowCastingSetting.Off,
                Transform = new Transform3D(Basis.LookingAt(segment, up), (previous + point) / 2f),
            });
            previous = point;
        }

        var tween = bolt.CreateTween();
        tween.TweenInterval(delay);
        tween.TweenCallback(Callable.From(() => bolt.Visible = true));
        tween.TweenInterval(0.05);
        tween.TweenCallback(Callable.From(() => bolt.Visible = false));
        tween.TweenInterval(0.03);
        tween.TweenCallback(Callable.From(() => bolt.Visible = true));
        tween.TweenProperty(material, "albedo_color:a", 0f, 0.2);
        tween.TweenCallback(Callable.From(bolt.QueueFree));
    }

    private static void FadeOut(MeshInstance3D node, Vector3 toScale, double seconds)
    {
        var tween = node.CreateTween().SetParallel();
        tween.TweenProperty(node, "scale", toScale, seconds).SetEase(Tween.EaseType.Out)
            .SetTrans(Tween.TransitionType.Cubic);
        tween.TweenProperty(node.MaterialOverride, "albedo_color:a", 0f, seconds).SetEase(Tween.EaseType.In);
        tween.Chain().TweenCallback(Callable.From(node.QueueFree));
    }

    private static ArrayMesh Build(List<Vector3> vertices)
    {
        var arrays = new Godot.Collections.Array();
        arrays.Resize((Int32)Mesh.ArrayType.Max);
        arrays[(Int32)Mesh.ArrayType.Vertex] = vertices.ToArray();
        var mesh = new ArrayMesh();
        mesh.AddSurfaceFromArrays(Mesh.PrimitiveType.Triangles, arrays);
        return mesh;
    }
}
