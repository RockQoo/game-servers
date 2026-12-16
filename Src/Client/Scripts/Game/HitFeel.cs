using Godot;

namespace GameClient.Game;

/// <summary>
/// 타격감 연출(전투 샌드박스에서 맞춘 값). 서버 판정 결과(<c>Z2CAttackNotify</c>)가 온 뒤에만 튼다 -- 판정은 하지 않는다.
/// 불꽃은 모든 타격, 히트스톱·화면 흔들림은 내가 때리거나 맞은 것만(남의 전투로 내 화면이 멈추지 않게).
/// </summary>
public sealed partial class HitFeel : Node
{
    private const float HitStopTimeScale = 0.05f;
    private const double HitStopSeconds = 0.05;
    private const double KillStopSeconds = 0.08;
    // 몰이 사냥처럼 한꺼번에 맞아도 화면이 계속 멈춰 있지 않게(실제 시간)
    private const double MinStopGap = 0.15;
    private const double ShakeSeconds = 0.15;
    // m
    private const float HitShake = 0.06f;
    private const float KillShake = 0.1f;
    private const float HurtShake = 0.12f;
    private const Int32 MsPerSecond = 1000;

    private const float SparkRadius = 0.04f;
    private const float SparkHeight = 0.08f;
    private const Int32 SparkRadialSegments = 6;
    private const Int32 SparkRings = 3;
    private const Int32 SparksPerHit = 10;
    private const float MinTowardLengthSquared = 0.0001f;
    // 때린 쪽 면으로 비키는 거리와 불꽃이 나는 높이(가슴 높이)
    private const float SparkToward = 0.3f;
    private const float SparkY = 0.9f;
    // 아래로는 조금만 튄다
    private const double SparkMinUp = -0.3;
    private const double SparkMinDistance = 0.5;
    private const double SparkMaxDistance = 1.0;
    private const double SparkSeconds = 0.25;

    private static readonly StandardMaterial3D s_sparkMaterial = new()
    {
        AlbedoColor = new Color("#ffd27a"),
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
    };
    private static readonly SphereMesh s_sparkMesh =
        new() { Radius = SparkRadius, Height = SparkHeight, RadialSegments = SparkRadialSegments, Rings = SparkRings };

    private readonly Node3D _world;
    private UInt64 _stopEndMs;
    private UInt64 _lastStopMs;
    private UInt64 _shakeEndMs;
    private float _shakeAmp;

    public HitFeel(Node3D world) => _world = world;

    public bool IsHitStopOn { get; set; } = true;
    public bool IsShakeOn { get; set; } = true;

    /// <summary>기술마다 히트스톱(초)·화면 흔들림(m). skills.csv hit_stop_ms·shake(전투 샌드박스 값).</summary>
    public readonly record struct Strength(double StopSeconds, float Shake)
    {
        public static Strength Of(GameClient.Net.SkillSpec? spec) => spec is { } known
            ? new Strength(known.HitStopMs / (double)MsPerSecond, known.Shake)
            : new Strength(HitStopSeconds, HitShake);
    }

    /// <param name="from">때린 쪽 위치(모르면 null). 불꽃이 그쪽 면에 튄다.</param>
    /// <param name="strength">때린 기술의 세기. 쓰러뜨린 한 방·내가 맞은 것은 공통 값보다 약해지지 않는다.</param>
    public void OnHit(Vector3 target, Vector3? from, bool isByMe, bool isOnMe, bool isKilled, Strength strength)
    {
        var toward = from is { } at && (at - target).LengthSquared() > MinTowardLengthSquared
            ? (at - target).Normalized() * SparkToward
            : Vector3.Zero;
        Spark(target + new Vector3(0, SparkY, 0) + toward);
        if (!isByMe && !isOnMe)
        {
            return;
        }

        var nowMs = Time.GetTicksMsec();
        if (IsHitStopOn && nowMs - _lastStopMs >= MinStopGap * MsPerSecond)
        {
            _lastStopMs = nowMs;
            var stop = isKilled ? Math.Max(strength.StopSeconds, KillStopSeconds) : strength.StopSeconds;
            _stopEndMs = nowMs + (UInt64)(stop * MsPerSecond);
            Engine.TimeScale = HitStopTimeScale;
        }

        if (IsShakeOn)
        {
            var shake = isOnMe ? Math.Max(strength.Shake, HurtShake)
                : isKilled ? Math.Max(strength.Shake, KillShake) : strength.Shake;
            _shakeAmp = Math.Max(_shakeAmp, shake);
            _shakeEndMs = nowMs + (UInt64)(ShakeSeconds * MsPerSecond);
        }
    }

    /// <summary>카메라에 더할 흔들림. 카메라를 옮긴 뒤 부른다.</summary>
    public Vector3 ShakeOffset()
    {
        var nowMs = Time.GetTicksMsec();
        if (nowMs >= _shakeEndMs)
        {
            _shakeAmp = 0;
            return Vector3.Zero;
        }

        var left = (_shakeEndMs - nowMs) / (float)(ShakeSeconds * MsPerSecond);
        return new Vector3((float)GD.RandRange(-1, 1), (float)GD.RandRange(-1, 1), 0) * _shakeAmp * left;
    }

    // 히트스톱은 시간 배율을 낮춰 모두 멈칫하게 하므로 끝나는 시각은 실제 시간으로 본다.
    public override void _Process(double delta)
    {
        if (Engine.TimeScale < 1 && Time.GetTicksMsec() >= _stopEndMs)
        {
            Engine.TimeScale = 1;
        }
    }

    // 화면을 떠날 때 멈춘 채 남지 않게.
    public override void _ExitTree() => Engine.TimeScale = 1;

    private void Spark(Vector3 at)
    {
        for (var i = 0; i < SparksPerHit; i++)
        {
            var spark = new MeshInstance3D
            {
                Mesh = s_sparkMesh,
                MaterialOverride = s_sparkMaterial,
                Position = at,
                CastShadow = GeometryInstance3D.ShadowCastingSetting.Off
            };
            _world.AddChild(spark);
            var direction = new Vector3((float)GD.RandRange(-1, 1), (float)GD.RandRange(SparkMinUp, 1),
                (float)GD.RandRange(-1, 1)).Normalized();
            var tween = spark.CreateTween().SetParallel();
            var flight = direction * (float)GD.RandRange(SparkMinDistance, SparkMaxDistance);
            tween.TweenProperty(spark, "position", at + flight, SparkSeconds)
                .SetEase(Tween.EaseType.Out).SetTrans(Tween.TransitionType.Cubic);
            tween.TweenProperty(spark, "scale", Vector3.Zero, SparkSeconds).SetEase(Tween.EaseType.In);
            tween.Chain().TweenCallback(Callable.From(spark.QueueFree));
        }
    }
}

/// <summary>맞을 때 모델이 하얗게 번쩍인다(모든 메시에 덧씌우는 재질 하나).</summary>
public sealed partial class HitFlash : Node
{
    private readonly StandardMaterial3D _overlay = new()
    {
        AlbedoColor = new Color(1, 1, 1, 0),
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
        Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
    };
    private const float DefaultFlashStrength = 0.75f;
    private const double DefaultFlashSeconds = 0.12;

    private Tween? _tween;

    public HitFlash(Node3D model) => Attach(model);

    public void Flash(float strength = DefaultFlashStrength, double seconds = DefaultFlashSeconds)
    {
        _tween?.Kill();
        _overlay.AlbedoColor = new Color(1, 1, 1, strength);
        _tween = CreateTween();
        _tween.TweenProperty(_overlay, "albedo_color:a", 0f, seconds);
    }

    private void Attach(Node node)
    {
        if (node is MeshInstance3D mesh)
        {
            mesh.MaterialOverlay = _overlay;
        }

        foreach (var child in node.GetChildren())
        {
            Attach(child);
        }
    }
}
