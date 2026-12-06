using Godot;

namespace GameClient.Game;

/// <summary>
/// 모델(.glb, polyfork 에서 받아 클립을 넣은 것 -- <c>Tools/Polyfork</c>) 창고. 모델마다 크기 단위가 달라서, 처음 읽을 때 메시 경계 상자를 재 두고
/// 만들 때마다 "바닥 가운데가 원점"이 되게 옮기고 목표 높이에 맞춰 키운다.
/// glb 장면을 통째로 복제하므로 안에 구워 둔 애니메이션(<see cref="AnimationPlayer"/>, idle·walk·attack·hit·die)도 같이 온다.
/// </summary>
public sealed class ModelLibrary
{
    /// <summary>캐릭터 모델 이름(로그인 화면 원판). 플레이어 모델은 직업(classes.csv 의 model)이 정하고, 직업을 모를 때(옛 서버)만 유닛 id(= playerId)로 고른다.</summary>
    public static readonly string[] Characters = ["knight", "mage"];

    /// <summary>장면이 없으면 null(분홍 상자로 대신한다).</summary>
    private readonly Dictionary<string, (PackedScene? Scene, Aabb Bounds)> cache_ = [];

    /// <summary>사람마다 다른 색(발밑 고리·이름). 모델이 둘뿐이라 같은 모습끼리는 이 색으로 가린다.</summary>
    private static readonly Color[] PlayerColors =
    [
        new("#4fc3f7"), new("#81c784"), new("#ff8a65"), new("#ba68c8"),
        new("#fff176"), new("#f06292"), new("#4db6ac"), new("#a1887f"),
    ];

    /// <summary>서버가 모든 클라이언트에게 똑같이 알려 주는 값(유닛 id)으로 모델을 고른다.</summary>
    public static string CharacterFor(long id) => Characters[Mix(id) % (ulong)Characters.Length];

    /// <summary>같은 id 로 색을 고른다. 모델과 다른 자리의 비트를 써서 모델이 같아도 색은 갈린다.</summary>
    public static Color ColorFor(long id) => PlayerColors[Mix(id) / (ulong)Characters.Length % (ulong)PlayerColors.Length];

    /// <summary>
    /// id 의 64비트 전부를 섞는다(SplitMix64 마무리 단계). 플레이어 id 는 시각 기반이라 아래쪽 비트가 사람마다 같아,
    /// 하위 비트로만 고르면 모두 같은 모델이 된다.
    /// </summary>
    private static ulong Mix(long id)
    {
        var z = unchecked((ulong)id + 0x9E3779B97F4A7C15UL);
        z = unchecked((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL);
        z = unchecked((z ^ (z >> 27)) * 0x94D049BB133111EBUL);
        return z ^ (z >> 31);
    }

    /// <summary>바닥 가운데가 원점이고 높이가 <paramref name="height"/>인 모델 노드를 만든다.</summary>
    public Node3D Create(string model, float height)
    {
        var (scene, bounds) = Load(model);
        var scale = bounds.Size.Y > 0.0001f ? height / bounds.Size.Y : 1f;
        var center = bounds.GetCenter();
        var root = new Node3D { Name = model };
        var fit = new Node3D
        {
            Scale = Vector3.One * scale,
            Position = new Vector3(-center.X, -bounds.Position.Y, -center.Z) * scale,
        };
        // polyfork 모델은 얼굴이 +Z 쪽이다(glTF 관례). 게임은 +X 를 앞으로 쓰므로(CharacterView.FacingOf) Y 로 90도 돌려 둔다.
        var turn = new Node3D { RotationDegrees = new Vector3(0, 90, 0) };
        root.AddChild(turn);
        turn.AddChild(fit);
        fit.AddChild(scene?.Instantiate<Node3D>() ?? MissingBox());
        return root;
    }

    /// <summary>
    /// 소품(나무 등). 캐릭터와 달리 크기를 맞추지 않는다 -- polyfork 소품은 실제 미터 크기라 그대로 세워야 캐릭터(실제 키)와
    /// 비율이 맞는다. 바닥 가운데만 원점에 맞춘다.
    /// </summary>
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

    /// <summary>모델 안의 애니메이션 재생기. 애니메이션을 굽지 않은 모델이면 null.</summary>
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
        if (cache_.TryGetValue(model, out var cached))
        {
            return cached;
        }

        var path = $"res://Assets/Models/{model}.glb";
        if (ResourceLoader.Exists(path) && GD.Load<PackedScene>(path) is { } scene && scene.Instantiate() is Node3D instance)
        {
            // 경계는 쉬는 자세(애니메이션 적용 전) 기준이다. 애니메이션이 키를 조금 바꿔도 발이 바닥에서 크게 뜨지 않는다.
            var bounds = MeasureBounds(instance, Transform3D.Identity);
            UseVertexColors(instance);
            instance.Free();
            if (bounds is { } found)
            {
                return cache_[model] = (scene, found);
            }
        }

        // 파일이 없으면 상자로 대신한다. 빠진 것이 눈에 띄도록 분홍색이다.
        GD.PushWarning($"모델 없음: {path}");
        return cache_[model] = (null, new Aabb(new Vector3(-0.5f, -0.5f, -0.5f), Vector3.One));
    }

    /// <summary>
    /// polyfork 모델은 텍스처 없이 정점 색(glTF COLOR_0)으로 칠해져 있는데, Godot 가져오기는 재질이 있으면 정점 색을 켜지 않아
    /// 하얗게 나온다. 재질은 장면의 모든 복제가 같이 쓰는 리소스라 처음 읽을 때 한 번 켜 두면 된다.
    /// </summary>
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
