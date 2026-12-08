using GameClient.Net;
using Godot;

namespace GameClient.Game;

public partial class LootView : Node3D
{
    private readonly Node3D spin_;
    private float time_;

    public LootView(ItemType type)
    {
        spin_ = new Node3D();
        AddChild(spin_);

        var gold = type == ItemType.None;
        spin_.AddChild(new MeshInstance3D
        {
            Mesh = gold
                ? new CylinderMesh { TopRadius = 0.28f, BottomRadius = 0.28f, Height = 0.08f }
                : new BoxMesh { Size = new Vector3(0.35f, 0.35f, 0.35f) },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = ColorOf(type),
                Metallic = gold ? 0.8f : 0f,
                Roughness = gold ? 0.3f : 0.7f,
                EmissionEnabled = true,
                Emission = ColorOf(type) * 0.25f,
            },
            RotationDegrees = gold ? new Vector3(90, 0, 0) : Vector3.Zero,
        });
    }

    public static string NameOf(ItemType type) => type switch
    {
        ItemType.None => "골드",
        ItemType.Feather => "깃털",
        ItemType.Fur => "털",
        ItemType.Claw => "발톱",
        _ => $"아이템#{(int)type}",
    };

    public static Color ColorOf(ItemType type) => type switch
    {
        ItemType.None => new Color("#f5c542"),
        ItemType.Feather => new Color("#f2f2f2"),
        ItemType.Fur => new Color("#e09a4f"),
        ItemType.Claw => new Color("#8a8f99"),
        _ => Colors.HotPink,
    };

    /// <summary>연출만(줍기 판정은 서버가 이미 끝냈다). 날아가는 동안 taker 가 사라지면 출발 자리에서 마저 작아진다.</summary>
    public void FlyTo(Node3D taker, float height)
    {
        SetProcess(false);
        var start = GlobalPosition;
        var tween = CreateTween().SetParallel();
        tween.TweenMethod(Callable.From<float>(t =>
        {
            var end = IsInstanceValid(taker) ? taker.GlobalPosition + new Vector3(0, height, 0) : start;
            GlobalPosition = start.Lerp(end, t) + new Vector3(0, Mathf.Sin(t * Mathf.Pi) * 0.6f, 0);   // 살짝 포물선
        }), 0f, 1f, 0.35).SetEase(Tween.EaseType.In).SetTrans(Tween.TransitionType.Quad);
        tween.TweenProperty(this, "scale", Vector3.One * 0.3f, 0.35).SetEase(Tween.EaseType.In);
        tween.Chain().TweenCallback(Callable.From(QueueFree));
    }

    public void Vanish()
    {
        var tween = CreateTween();
        tween.TweenProperty(this, "scale", Vector3.Zero, 0.3).SetEase(Tween.EaseType.In);
        tween.TweenCallback(Callable.From(QueueFree));
    }

    public override void _Process(double delta)
    {
        time_ += (float)delta;
        spin_.Position = new Vector3(0, 0.45f + (Mathf.Sin(time_ * 3f) * 0.08f), 0);
        spin_.Rotation = new Vector3(0, time_ * 2f, 0);
    }
}
