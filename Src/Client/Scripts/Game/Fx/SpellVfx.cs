using Godot;

namespace GameClient.Game.Fx;

/// <summary>
/// 마법 효과(도형 + 트윈). polyfork 에 VFX 가 없어 맞았는지 알아볼 만큼만 만든다.
/// 전투 샌드박스와 게임 화면이 같이 쓴다(크기는 m).
/// </summary>
public static class SpellVfx
{
    /// <summary>arc 가 이 값이면 둘레 전부.</summary>
    public const float FullCircleDegrees = 360f;

    // 부채꼴은 이 각도마다 한 조각, 적어도 MinSectorSegments 조각
    private const float DegreesPerSegment = 6f;
    private const Int32 MinSectorSegments = 8;
    // 원뿔 옆 변 테두리의 반폭(m)
    private const float ConeSideHalfWidthMeters = 0.04f;
    private const Int32 OrbRadialSegments = 12;
    private const Int32 OrbRings = 6;
    private const float OrbLighten = 0.3f;
    private const float OrbAlpha = 0.95f;
    private const double MinFlySeconds = 0.01;
    // 터짐: 구가 나오는 높이, 처음 크기 비율, 구가 부푸는 비율(radius 의), 바닥 고리
    private const double DefaultBurstSeconds = 0.35;
    private const float BurstBallHeightMeters = 0.3f;
    private const float BurstStartScale = 0.2f;
    private const float BurstBallRadiusRatio = 0.7f;
    private const float BurstRingInnerRatio = 0.85f;
    private const float BurstRingAlpha = 0.9f;
    private const float BurstRingHeightMeters = 0.05f;
    // 고리는 구보다 이 배만큼 오래 퍼진다
    private const double BurstRingSecondsRatio = 1.3;
    // 바닥 모양 번쩍임
    private const double DefaultFlashSeconds = 0.3;
    private const float FlashLighten = 0.4f;
    private const float FlashAlpha = 0.85f;
    private const float FlashHeightMeters = 0.06f;
    // 얼음 창 결정
    private const float SpikeThicknessMeters = 0.35f;
    private const float SpikeLighten = 0.3f;
    private const float SpikeAlpha = 0.9f;
    private const float SpikeHeightMeters = 0.8f;
    private const float SpikeStartScale = 0.05f;
    private const double SpikeGrowSeconds = 0.1;
    private const double SpikeFadeSeconds = 0.3;
    // 번개: 마디가 흔들리는 폭(m), 거의 수직인 마디로 보는 기준, 굵기, 깜빡임(보임 → 꺼짐 → 보임 → 사라짐)
    private const float LightningLighten = 0.5f;
    private const double LightningJitterMeters = 0.35;
    private const float NearVerticalDot = 0.95f;
    private const float LightningWidth = 0.07f;
    private const double LightningFirstShowSeconds = 0.05;
    private const double LightningBlinkOffSeconds = 0.03;
    private const double LightningFadeSeconds = 0.2;

    /// <summary>바닥 방향 → Y 회전(+X 가 0). 모델 앞쪽이 +X 다.</summary>
    public static float FacingOf(Vector3 direction) => Mathf.Atan2(-direction.Z, direction.X);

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
        var segments = Math.Max(MinSectorSegments, (Int32)(arcDegrees / DegreesPerSegment));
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
        if (inner > 0 && arcDegrees < FullCircleDegrees)
        {
            foreach (var a in new[] { -half, half })
            {
                var along = new Vector3(Mathf.Cos(a), 0, -Mathf.Sin(a));
                var side = new Vector3(-along.Z, 0, along.X) * ConeSideHalfWidthMeters;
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
        Mesh = new SphereMesh
        {
            Radius = radius,
            Height = radius * 2,
            RadialSegments = OrbRadialSegments,
            Rings = OrbRings,
        },
        MaterialOverride = Glow(tint.Lightened(OrbLighten), OrbAlpha),
        CastShadow = GeometryInstance3D.ShadowCastingSetting.Off,
    };

    /// <summary>from 에서 to 로 seconds 동안 나는 구(화염구·운석).</summary>
    public static MeshInstance3D Fly(Node parent, Vector3 from, Vector3 to, double seconds, Color tint, float radius)
    {
        var orb = Orb(tint, radius);
        orb.Position = from;
        parent.AddChild(orb);
        var tween = orb.CreateTween();
        tween.TweenProperty(orb, "position", to, Math.Max(MinFlySeconds, seconds)).SetEase(Tween.EaseType.In)
            .SetTrans(Tween.TransitionType.Quad);
        tween.TweenCallback(Callable.From(orb.QueueFree));
        return orb;
    }

    /// <summary>터짐: 둥근 구가 radius 까지 부풀며 사라지고 바닥 고리가 퍼진다.</summary>
    public static void Burst(Node parent, Vector3 at, float radius, Color tint, double seconds = DefaultBurstSeconds)
    {
        var ball = Orb(tint, 1f);
        ball.Position = at + new Vector3(0, BurstBallHeightMeters, 0);
        ball.Scale = Vector3.One * BurstStartScale;
        parent.AddChild(ball);
        FadeOut(ball, Vector3.One * radius * BurstBallRadiusRatio, seconds);

        var ring = new MeshInstance3D
        {
            Mesh = Sector(BurstRingInnerRatio, 1f, FullCircleDegrees),
            MaterialOverride = Glow(tint, BurstRingAlpha),
            Position = at + new Vector3(0, BurstRingHeightMeters, 0),
            Scale = Vector3.One * BurstStartScale
        };
        parent.AddChild(ring);
        FadeOut(ring, new Vector3(radius, 1, radius), seconds * BurstRingSecondsRatio);
    }

    /// <summary>바닥 모양(얼음 창 띠·냉기 부채꼴)이 번쩍 빛나고 사라진다.</summary>
    public static void Flash(Node parent, Mesh shape, Vector3 at, float facing, Color tint,
        double seconds = DefaultFlashSeconds)
    {
        var flash = new MeshInstance3D
        {
            Mesh = shape,
            MaterialOverride = Glow(tint.Lightened(FlashLighten), FlashAlpha),
            Position = at + new Vector3(0, FlashHeightMeters, 0),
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
            Mesh = new PrismMesh { Size = new Vector3(SpikeThicknessMeters, length, SpikeThicknessMeters) },
            MaterialOverride = Glow(tint.Lightened(SpikeLighten), SpikeAlpha),
            Position = from + (direction * length / 2f) + new Vector3(0, SpikeHeightMeters, 0),
            // Y 로 긴 프리즘을 눕혀 끝이 앞(+X)을 보게
            Rotation = new Vector3(0, FacingOf(direction), -Mathf.Pi / 2f),
            Scale = new Vector3(1, SpikeStartScale, 1),
        };
        parent.AddChild(spike);
        var tween = spike.CreateTween();
        tween.TweenProperty(spike, "scale", Vector3.One, SpikeGrowSeconds).SetEase(Tween.EaseType.Out);
        tween.TweenProperty(spike.MaterialOverride, "albedo_color:a", 0f, SpikeFadeSeconds);
        tween.TweenCallback(Callable.From(spike.QueueFree));
    }

    /// <summary>번개 한 줄기: 꺾인 마디 여럿이 delay 뒤 나타나 깜빡이며 사라진다.</summary>
    public static void Lightning(Node parent, Vector3 from, Vector3 to, Color tint, double delay)
    {
        var bolt = new Node3D { Visible = false };
        parent.AddChild(bolt);
        var material = Glow(tint.Lightened(LightningLighten), 1f);
        AddBoltSegments(bolt, from, to, material);
        BlinkBolt(bolt, material, delay);
    }

    private static void AddBoltSegments(Node3D bolt, Vector3 from, Vector3 to, Material material)
    {
        const Int32 Joints = 7;
        var previous = from;
        for (var i = 1; i <= Joints; i++)
        {
            var point = from.Lerp(to, (float)i / Joints);
            if (i < Joints)
            {
                point += new Vector3((float)GD.RandRange(-LightningJitterMeters, LightningJitterMeters),
                    (float)GD.RandRange(-LightningJitterMeters, LightningJitterMeters),
                    (float)GD.RandRange(-LightningJitterMeters, LightningJitterMeters));
            }

            var segment = point - previous;
            var up = Mathf.Abs(segment.Normalized().Dot(Vector3.Up)) > NearVerticalDot ? Vector3.Right : Vector3.Up;
            bolt.AddChild(new MeshInstance3D
            {
                Mesh = new BoxMesh { Size = new Vector3(LightningWidth, LightningWidth, segment.Length()) },
                MaterialOverride = material,
                CastShadow = GeometryInstance3D.ShadowCastingSetting.Off,
                Transform = new Transform3D(Basis.LookingAt(segment, up), (previous + point) / 2f),
            });
            previous = point;
        }
    }

    private static void BlinkBolt(Node3D bolt, StandardMaterial3D material, double delay)
    {
        var tween = bolt.CreateTween();
        tween.TweenInterval(delay);
        tween.TweenCallback(Callable.From(() => bolt.Visible = true));
        tween.TweenInterval(LightningFirstShowSeconds);
        tween.TweenCallback(Callable.From(() => bolt.Visible = false));
        tween.TweenInterval(LightningBlinkOffSeconds);
        tween.TweenCallback(Callable.From(() => bolt.Visible = true));
        tween.TweenProperty(material, "albedo_color:a", 0f, LightningFadeSeconds);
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
