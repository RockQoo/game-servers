using GameClient.Game;
using GameClient.Ui;
using Godot;

namespace GameClient.Sandbox;

/// <summary>모델 + 애니메이션 + 맞을 때 번쩍임. 움직임·판단은 부르는 쪽이 한다.</summary>
public sealed partial class SandboxActor : Node3D
{
    private readonly Node3D _body;
    private readonly AnimationPlayer? _animator;
    private readonly StandardMaterial3D _flash = new()
    {
        AlbedoColor = new Color(1, 1, 1, 0),
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
        Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
    };
    private readonly float _height;
    private float _facing;
    private Tween? _flashTween;

    public SandboxActor(Node3D model, float height, IEnumerable<string> loops)
    {
        _height = height;
        _body = new Node3D();
        _body.AddChild(model);
        AddChild(_body);
        CollectMeshes(model);

        _animator = ModelLibrary.FindAnimator(model);
        if (_animator is not null)
        {
            foreach (var loop in loops.Where(name => _animator.HasAnimation(name)))
            {
                _animator.GetAnimation(loop).LoopMode = Animation.LoopModeEnum.Linear;
            }
        }
    }

    public float Height => _height;

    /// <summary>모델은 얼굴이 +X 다(ModelLibrary.Create). 각 θ 는 +X 를 (cos θ, 0, -sin θ) 로 보낸다.</summary>
    public float Facing
    {
        get => _facing;
        set
        {
            _facing = value;
            _body.Rotation = new Vector3(0, value, 0);
        }
    }

    public Vector3 Forward => new(Mathf.Cos(_facing), 0, -Mathf.Sin(_facing));

    public static float FacingOf(Vector3 direction) => Mathf.Atan2(-direction.Z, direction.X);

    public void TurnTowards(Vector3 direction, float dt, float rate = 16f)
    {
        if (direction.LengthSquared() > 0.0001f)
        {
            Facing = Mathf.LerpAngle(_facing, FacingOf(direction), Mathf.Clamp(dt * rate, 0f, 1f));
        }
    }

    public string Current => _animator?.CurrentAnimation ?? string.Empty;

    public double ClipLength(string clip) =>
        _animator is not null && _animator.HasAnimation(clip) ? _animator.GetAnimation(clip).Length : 0;

    /// <summary>restart = 같은 클립이 돌고 있어도 처음부터(한 번 트는 동작).</summary>
    public void Play(string clip, float speed = 1f, double blend = 0.1, bool shouldRestart = false)
    {
        if (_animator is null || !_animator.HasAnimation(clip))
        {
            return;
        }

        // 같은 클립을 다시 Play 하면 이어서 돈다: 처음부터 틀려면 먼저 멈춘다(자세는 남겨 섞기가 튀지 않게).
        if (shouldRestart && _animator.CurrentAnimation == clip)
        {
            _animator.Stop(keepState: true);
        }

        _animator.Play(clip, customBlend: blend, customSpeed: speed);
    }

    public void Flash(float strength = 0.75f, double seconds = 0.12)
    {
        _flashTween?.Kill();
        _flash.AlbedoColor = new Color(1, 1, 1, strength);
        _flashTween = CreateTween();
        _flashTween.TweenProperty(_flash, "albedo_color:a", 0f, seconds);
    }

    public void FloatText(string text, Color color, Int32 size = 64)
    {
        var label =
            UiKit.Nameplate(text, new Vector3((float)GD.RandRange(-0.35, 0.35), _height + 0.3f, 0), color, size: size);
        label.RenderPriority = 3;
        AddChild(label);
        var tween = label.CreateTween().SetParallel();
        tween.TweenProperty(label, "position:y", _height + 1.2f, 0.7).SetEase(Tween.EaseType.Out)
            .SetTrans(Tween.TransitionType.Cubic);
        tween.TweenProperty(label, "modulate:a", 0f, 0.7).SetEase(Tween.EaseType.In);
        tween.Chain().TweenCallback(Callable.From(label.QueueFree));
    }

    private void CollectMeshes(Node node)
    {
        if (node is MeshInstance3D mesh)
        {
            mesh.MaterialOverlay = _flash;
        }

        foreach (var child in node.GetChildren())
        {
            CollectMeshes(child);
        }
    }
}
