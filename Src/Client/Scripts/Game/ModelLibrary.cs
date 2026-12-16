using Godot;

namespace GameClient.Game;

/// <summary>
/// 모델마다 크기 단위가 달라서 처음 읽을 때 경계 상자를 재 두고, 만들 때마다 바닥 가운데를 원점에 두고 목표 높이로 키운다.
/// glb 장면을 통째로 복제하므로 구워 둔 애니메이션도 같이 온다.
/// </summary>
public sealed class ModelLibrary
{
    /// <summary>플레이어 모델은 직업(classes.csv 의 model)이 정하고, 모르는 직업일 때만 이것 중에서 유닛 id 로 고른다.</summary>
    public static readonly string[] Characters = ["knight", "mage", "archer"];

    // 장면이 없으면 null(분홍 상자로 대신한다).
    private readonly Dictionary<string, (PackedScene? Scene, Aabb Bounds)> _cache = [];

    // 모델이 둘뿐이라 같은 모습끼리는 이 색으로 가린다.
    private static readonly Color[] s_playerColors =
    [
        new("#4fc3f7"), new("#81c784"), new("#ff8a65"), new("#ba68c8"),
        new("#fff176"), new("#f06292"), new("#4db6ac"), new("#a1887f"),
    ];

    // 유닛 id 로 고른다: 모든 클라이언트가 같은 모델을 본다.
    public static string CharacterFor(Int64 id) => Characters[Mix(id) % (UInt64)Characters.Length];

    // 모델과 다른 자리의 비트를 써서 모델이 같아도 색은 갈린다.
    public static Color ColorFor(Int64 id) =>
        s_playerColors[Mix(id) / (UInt64)Characters.Length % (UInt64)s_playerColors.Length];

    private const UInt64 SplitMixGamma = 0x9E3779B97F4A7C15UL;
    private const UInt64 SplitMixMultiplier1 = 0xBF58476D1CE4E5B9UL;
    private const UInt64 SplitMixMultiplier2 = 0x94D049BB133111EBUL;
    private const Int32 SplitMixShift1 = 30;
    private const Int32 SplitMixShift2 = 27;
    private const Int32 SplitMixShift3 = 31;
    private const float MinModelHeight = 0.0001f;
    private static readonly Vector3 s_faceForwardDegrees = new(0, 90, 0);
    private static readonly Vector3 s_missingBoxCorner = new(-0.5f, -0.5f, -0.5f);

    // SplitMix64 마무리 단계로 64비트 전부를 섞는다: 플레이어 id 는 시각 기반이라 하위 비트로만 고르면 모두 같은 모델이 된다.
    private static UInt64 Mix(Int64 id)
    {
        var z = unchecked((UInt64)id + SplitMixGamma);
        z = unchecked((z ^ (z >> SplitMixShift1)) * SplitMixMultiplier1);
        z = unchecked((z ^ (z >> SplitMixShift2)) * SplitMixMultiplier2);
        return z ^ (z >> SplitMixShift3);
    }

    public Node3D Create(string model, float height)
    {
        var (scene, bounds) = Load(model);
        var scale = bounds.Size.Y > MinModelHeight ? height / bounds.Size.Y : 1f;
        var center = bounds.GetCenter();
        var root = new Node3D { Name = model };
        var fit = new Node3D
        {
            Scale = Vector3.One * scale,
            Position = new Vector3(-center.X, -bounds.Position.Y, -center.Z) * scale,
        };
        // polyfork 모델은 얼굴이 +Z(glTF 관례)인데 게임은 +X 를 앞으로 쓴다(CharacterView.FacingOf).
        var turn = new Node3D { RotationDegrees = s_faceForwardDegrees };
        root.AddChild(turn);
        turn.AddChild(fit);
        fit.AddChild(scene?.Instantiate<Node3D>() ?? MissingBox());
        return root;
    }

    /// <summary>크기를 맞추지 않는다: polyfork 소품은 실제 미터 크기라 그대로 세워야 캐릭터와 비율이 맞는다.</summary>
    public Node3D CreateProp(string model)
    {
        var (scene, bounds) = Load(model);
        var center = bounds.GetCenter();
        var root = new Node3D { Name = model };
        var fit = new Node3D { Position = new Vector3(-center.X, -bounds.Position.Y, -center.Z) };
        root.AddChild(fit);
        fit.AddChild(scene?.Instantiate<Node3D>() ?? MissingBox());
        return root;
    }

    /// <summary>애니메이션을 굽지 않은 모델이면 null.</summary>
    public static AnimationPlayer? FindAnimator(Node node)
    {
        if (node is AnimationPlayer player)
        {
            return player;
        }

        foreach (var child in node.GetChildren())
        {
            if (FindAnimator(child) is { } found)
            {
                return found;
            }
        }

        return null;
    }

    private (PackedScene? Scene, Aabb Bounds) Load(string model)
    {
        if (_cache.TryGetValue(model, out var cached))
        {
            return cached;
        }

        var path = $"res://Assets/Models/{model}.glb";
        if (ResourceLoader.Exists(path) && GD.Load<PackedScene>(path) is { } scene
            && scene.Instantiate() is Node3D instance)
        {
            // 경계는 쉬는 자세(애니메이션 적용 전) 기준이다.
            var bounds = MeasureBounds(instance, Transform3D.Identity);
            UseVertexColors(instance);
            instance.Free();
            if (bounds is { } found)
            {
                return _cache[model] = (scene, found);
            }
        }

        GD.PushWarning($"모델 없음: {path}");
        return _cache[model] = (null, new Aabb(s_missingBoxCorner, Vector3.One));
    }

    // polyfork 모델은 정점 색(COLOR_0)으로 칠했는데 Godot 가져오기는 재질이 있으면 정점 색을 켜지 않아 하얗게 나온다.
    // 재질은 모든 복제가 같이 쓰는 리소스라 처음 읽을 때 한 번만 켜면 된다.
    private static void UseVertexColors(Node node)
    {
        if (node is MeshInstance3D { Mesh: { } mesh })
        {
            for (var surface = 0; surface < mesh.GetSurfaceCount(); surface++)
            {
                if (mesh.SurfaceGetMaterial(surface) is BaseMaterial3D material)
                {
                    material.VertexColorUseAsAlbedo = true;
                }
            }
        }

        foreach (var child in node.GetChildren())
        {
            UseVertexColors(child);
        }
    }

    private static MeshInstance3D MissingBox() => new()
    {
        Mesh = new BoxMesh { Size = Vector3.One, Material = new StandardMaterial3D { AlbedoColor = Colors.HotPink } },
    };

    private static Aabb? MeasureBounds(Node node, Transform3D parent)
    {
        var transform = node is Node3D spatial ? parent * spatial.Transform : parent;
        Aabb? bounds = node is MeshInstance3D { Mesh: { } mesh, Visible: true } ? transform * mesh.GetAabb() : null;
        foreach (var child in node.GetChildren())
        {
            if (MeasureBounds(child, transform) is { } inner)
            {
                bounds = bounds is { } outer ? outer.Merge(inner) : inner;
            }
        }

        return bounds;
    }
}
