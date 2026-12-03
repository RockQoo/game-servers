using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 바닥에 떨어진 룻 하나. 골드는 노란 동전, 아이템은 종류별 색의 작은 상자로 그리고, 제자리에서 돌며 살짝 떠오른다.
/// 서버가 시야에서 빼면(주워졌거나 30초가 지났다) 사라진다.
/// </summary>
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
            // 동전은 세워서 돌린다.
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

    private static Color ColorOf(ItemType type) => type switch
    {
        ItemType.None => new Color("#f5c542"),
        ItemType.Feather => new Color("#f2f2f2"),
        ItemType.Fur => new Color("#e09a4f"),
        ItemType.Claw => new Color("#8a8f99"),
        _ => Colors.HotPink,
    };

    public override void _Process(double delta)
    {
        time_ += (float)delta;
        spin_.Position = new Vector3(0, 0.45f + (Mathf.Sin(time_ * 3f) * 0.08f), 0);
        spin_.Rotation = new Vector3(0, time_ * 2f, 0);
    }
}
