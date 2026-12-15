using GameClient.Net;
using Godot;

namespace GameClient.Game;

public partial class LootView : Node3D
{
    private readonly Node3D _spin;
    private float _time;

    /// <summary>type = 아이템 번호(items.csv id), 0 = 골드.</summary>
    public LootView(UInt16 type)
    {
        _spin = new Node3D();
        AddChild(_spin);

        var isGold = type == Gold;
        _spin.AddChild(new MeshInstance3D
        {
            Mesh = isGold
                ? new CylinderMesh { TopRadius = 0.28f, BottomRadius = 0.28f, Height = 0.08f }
                : new BoxMesh { Size = new Vector3(0.35f, 0.35f, 0.35f) },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = ColorOf(type),
                Metallic = isGold ? 0.8f : 0f,
                Roughness = isGold ? 0.3f : 0.7f,
                EmissionEnabled = true,
                Emission = ColorOf(type) * 0.25f,
            },
            RotationDegrees = isGold ? new Vector3(90, 0, 0) : Vector3.Zero,
        });
    }

    /// <summary>룻 variant 0 = 골드(아이템 번호는 1부터).</summary>
    public const UInt16 Gold = 0;

    public static string NameOf(UInt16 type) =>
        type == Gold ? "골드" : GameData.Instance.ItemTable.Find(type)?.Name ?? $"아이템#{type}";

    /// <summary>재료는 번호마다 정한 색, 물약은 HP 빨강·MP 파랑, 모르는 번호는 분홍.</summary>
    public static Color ColorOf(UInt16 type)
    {
        if (type == Gold)
        {
            return new Color("#f5c542");
        }
        var item = GameData.Instance.ItemTable.Find(type);
        return item switch
        {
            null => Colors.HotPink,
            { ItemType: ItemType.Potion, Hp: > 0 } => new Color("#e0464a"),
            { ItemType: ItemType.Potion } => new Color("#4a78e0"),
            { Id: 1 } => new Color("#f2f2f2"),
            { Id: 2 } => new Color("#e09a4f"),
            _ => new Color("#8a8f99"),
        };
    }

    /// <summary>연출만(줍기 판정은 서버가 이미 끝냈다). 날아가는 동안 taker 가 사라지면 출발 자리에서 마저 작아진다.</summary>
    public void FlyTo(Node3D taker, float height)
    {
        SetProcess(false);
        var start = GlobalPosition;
        var tween = CreateTween().SetParallel();
        tween.TweenMethod(Callable.From<float>(t =>
        {
            var end = IsInstanceValid(taker) ? taker.GlobalPosition + new Vector3(0, height, 0) : start;
            // 살짝 포물선
            GlobalPosition = start.Lerp(end, t) + new Vector3(0, Mathf.Sin(t * Mathf.Pi) * 0.6f, 0);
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
        _time += (float)delta;
        _spin.Position = new Vector3(0, 0.45f + (Mathf.Sin(_time * 3f) * 0.08f), 0);
        _spin.Rotation = new Vector3(0, _time * 2f, 0);
    }
}
