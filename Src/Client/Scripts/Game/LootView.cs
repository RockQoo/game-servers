using GameClient.Net;
using Godot;

namespace GameClient.Game;

public partial class LootView : Node3D
{
    private const float CoinRadius = 0.28f;
    private const float CoinThickness = 0.08f;
    private const float ItemBoxSize = 0.35f;
    private const float CoinMetallic = 0.8f;
    private const float CoinRoughness = 0.3f;
    private const float ItemRoughness = 0.7f;
    private const float EmissionRatio = 0.25f;
    // 원기둥을 눕혀 동전처럼
    private static readonly Vector3 s_coinRotationDegrees = new(90, 0, 0);
    private const float FlyArcHeight = 0.6f;
    private const double FlySeconds = 0.35;
    private const float FlyEndScale = 0.3f;
    private const double VanishSeconds = 0.3;
    private const float BobBaseY = 0.45f;
    private const float BobSpeed = 3f;
    private const float BobHeight = 0.08f;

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
                ? new CylinderMesh { TopRadius = CoinRadius, BottomRadius = CoinRadius, Height = CoinThickness }
                : new BoxMesh { Size = new Vector3(ItemBoxSize, ItemBoxSize, ItemBoxSize) },
            MaterialOverride = new StandardMaterial3D
            {
                AlbedoColor = ColorOf(type),
                Metallic = isGold ? CoinMetallic : 0f,
                Roughness = isGold ? CoinRoughness : ItemRoughness,
                EmissionEnabled = true,
                Emission = ColorOf(type) * EmissionRatio,
            },
            RotationDegrees = isGold ? s_coinRotationDegrees : Vector3.Zero,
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
            GlobalPosition = start.Lerp(end, t) + new Vector3(0, Mathf.Sin(t * Mathf.Pi) * FlyArcHeight, 0);
        }), 0f, 1f, FlySeconds).SetEase(Tween.EaseType.In).SetTrans(Tween.TransitionType.Quad);
        tween.TweenProperty(this, "scale", Vector3.One * FlyEndScale, FlySeconds).SetEase(Tween.EaseType.In);
        tween.Chain().TweenCallback(Callable.From(QueueFree));
    }

    public void Vanish()
    {
        var tween = CreateTween();
        tween.TweenProperty(this, "scale", Vector3.Zero, VanishSeconds).SetEase(Tween.EaseType.In);
        tween.TweenCallback(Callable.From(QueueFree));
    }

    public override void _Process(double delta)
    {
        _time += (float)delta;
        _spin.Position = new Vector3(0, BobBaseY + (Mathf.Sin(_time * BobSpeed) * BobHeight), 0);
        _spin.Rotation = new Vector3(0, _time * 2f, 0);
    }
}
