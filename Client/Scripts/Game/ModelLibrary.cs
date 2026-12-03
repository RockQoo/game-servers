using Godot;

namespace GameClient.Game;

/// <summary>
/// 도형 캐릭터(.glb) 창고. 모델마다 크기 단위가 달라서, 읽을 때 메시 경계 상자를 재서
/// "바닥 가운데가 원점"이 되게 옮기고 목표 높이에 맞춰 키운다.
/// </summary>
public sealed class ModelLibrary
{
    /// <summary>모델을 이루는 메시 하나와 모델 원점 기준 위치. 노드가 아니라 값만 들고 있다.</summary>
    private readonly record struct Part(Mesh Mesh, Transform3D Transform);

    /// <summary>캐릭터 모델 이름. 유닛 id(= playerId)로 하나를 고르므로 다른 클라이언트에서도 같은 사람은 같은 모습이다.</summary>
    public static readonly string[] Characters =
    [
        "hero_box", "ball_buddy", "star_kid", "dome_mage", "tri_rogue", "pillar_chef", "pyramid_monk", "hex_guard",
    ];

    private readonly Dictionary<string, (Part[] Parts, Aabb Bounds)> cache_ = [];

    /// <summary>서버가 모든 클라이언트에게 똑같이 알려 주는 값(유닛 id)으로 모델을 고른다.</summary>
    public static string CharacterFor(uint id) => Characters[id % (uint)Characters.Length];

    /// <summary>바닥 가운데가 원점이고 높이가 <paramref name="height"/>인 모델 노드를 만든다.</summary>
    public Node3D Create(string model, float height)
    {
        var (parts, bounds) = Load(model);
        var scale = bounds.Size.Y > 0.0001f ? height / bounds.Size.Y : 1f;
        var center = bounds.GetCenter();
        var root = new Node3D { Name = model };
        var fit = new Node3D
        {
            Scale = Vector3.One * scale,
            Position = new Vector3(-center.X, -bounds.Position.Y, -center.Z) * scale,
        };
        root.AddChild(fit);
        foreach (var part in parts)
        {
            fit.AddChild(new MeshInstance3D { Mesh = part.Mesh, Transform = part.Transform });
        }

        return root;
    }

    private (Part[] Parts, Aabb Bounds) Load(string model)
    {
        if (cache_.TryGetValue(model, out var cached))
        {
            return cached;
        }

        var parts = new List<Part>();
        var path = $"res://Assets/Models/{model}.glb";
        if (ResourceLoader.Exists(path) && GD.Load<PackedScene>(path).Instantiate() is Node3D instance)
        {
            Collect(instance, Transform3D.Identity, parts);
            instance.Free();
        }

        if (parts.Count == 0)
        {
            // 파일이 없으면 상자로 대신한다. 빠진 것이 눈에 띄도록 분홍색이다.
            GD.PushWarning($"모델 없음: {path}");
            var box = new BoxMesh { Size = Vector3.One, Material = new StandardMaterial3D { AlbedoColor = Colors.HotPink } };
            parts.Add(new Part(box, Transform3D.Identity));
        }

        var bounds = parts.Select(part => part.Transform * part.Mesh.GetAabb()).Aggregate((a, b) => a.Merge(b));
        return cache_[model] = ([.. parts], bounds);
    }

    private static void Collect(Node node, Transform3D parent, List<Part> parts)
    {
        var transform = node is Node3D spatial ? parent * spatial.Transform : parent;
        if (node is MeshInstance3D { Mesh: { } mesh, Visible: true })
        {
            parts.Add(new Part(mesh, transform));
        }

        foreach (var child in node.GetChildren())
        {
            Collect(child, transform, parts);
        }
    }
}
