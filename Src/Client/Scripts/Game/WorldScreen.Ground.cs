using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    // ---- 바닥 ----

    // 바닥(존 판·이름)·경계선·울타리, 미터. 바깥 바닥은 월드보다 넓게 깔아 끝이 보이지 않게 한다.
    private const Int32 OuterGroundScale = 4;
    private const float OuterGroundY = -0.02f;
    private const float FloorTextLift = 0.02f;
    private const Int32 ZoneNameFontSize = 140;
    private const float ZoneNameOffsetZ = 3.5f;
    private const Int32 ZoneInfoFontSize = 56;
    private const float ZoneInfoOffsetZ = 6f;
    private const float FloorTextPixelSize = 0.02f;
    private static readonly Color s_floorTextColor = new(1, 1, 1, 0.25f);
    private static readonly Vector3 s_floorTextRotationDegrees = new(-90, 0, 0);
    private const float BorderEmissionEnergy = 0.8f;
    private const float BorderY = 0.01f;
    private const float BorderWidth = 0.25f;
    private const float BorderHeight = 0.04f;
    private const float FenceRoughness = 0.9f;
    private const float FenceY = 0.3f;
    private const float FenceHeight = 0.6f;
    private const float FenceThickness = 0.3f;
    // 큰 나무 간격은 spacing 의 0.7~1.3 배, 울타리에서 3~10 바깥
    private const float TreeSpacingMin = 0.7f;
    private const float TreeSpacingJitter = 0.6f;
    private const float TreeOutwardMin = 3f;
    private const float TreeOutwardJitter = 7f;
    // 훈련장 바닥은 존 판 바로 위(경계선 높이)에 깐다
    private const float TrainingFloorY = 0.01f;
    private static readonly Color s_trainingFloorColor = new("#a89660");

    private static void BuildGround(Node3D world, ModelLibrary models)
    {
        var width = ZoneLayout.WorldMaxX * WorldScale;
        var depth = ZoneLayout.WorldMaxY * WorldScale;
        var size = ZoneLayout.ZoneSize * WorldScale;

        world.AddChild(new MeshInstance3D
        {
            Mesh = new PlaneMesh { Size = new Vector2(width * OuterGroundScale, depth * OuterGroundScale) },
            MaterialOverride = new StandardMaterial3D { AlbedoColor = new Color("#2f3b2c"), Roughness = 1 },
            Position = new Vector3(width / 2, OuterGroundY, -depth / 2),
        });

        foreach (var zoneId in ZoneLayout.Ids)
        {
            var (cx, cy) = ZoneLayout.CenterOf(zoneId);
            var center = ToWorld(cx, cy);
            world.AddChild(new MeshInstance3D
            {
                Mesh = new PlaneMesh { Size = new Vector2(size, size) },
                MaterialOverride =
                    new StandardMaterial3D { AlbedoColor = new Color(ZoneLayout.GroundOf(zoneId)), Roughness = 1 },
                Position = center,
            });

            world.AddChild(FloorText(ZoneLayout.NameOf(zoneId), ZoneNameFontSize,
                center + new Vector3(0, FloorTextLift, ZoneNameOffsetZ)));
            world.AddChild(FloorText($"ZONE {zoneId} · {ZoneLayout.ProcessOf(zoneId)}", ZoneInfoFontSize,
                center + new Vector3(0, FloorTextLift, ZoneInfoOffsetZ)));
        }

        // 경계선 색: 같은 프로세스 안 핸드오프(Info)와 프로세스 사이 핸드오프(Accent). 기본 배치는 zones.csv server 열.
        var sameProcess = new StandardMaterial3D
        {
            AlbedoColor = UiKit.Info,
            EmissionEnabled = true,
            Emission = UiKit.Info,
            EmissionEnergyMultiplier = BorderEmissionEnergy,
        };
        var crossProcess = new StandardMaterial3D
        {
            AlbedoColor = UiKit.Accent,
            EmissionEnabled = true,
            Emission = UiKit.Accent,
            EmissionEnergyMultiplier = BorderEmissionEnergy,
        };
        for (var row = 0; row < ZoneLayout.ZoneRows; row++)
        {
            for (var column = 0; column < ZoneLayout.ZonesPerRow; column++)
            {
                var zoneId = ZoneLayout.IdAt(column, row);
                var minX = ZoneLayout.MinXOf(zoneId) * WorldScale;
                var minY = ZoneLayout.MinYOf(zoneId) * WorldScale;
                if (ZoneLayout.IdAt(column + 1, row) is var east and not 0)
                {
                    var material = ZoneLayout.IsSameProcess(zoneId, east) ? sameProcess : crossProcess;
                    world.AddChild(Strip(new Vector3(minX + size, BorderY, -(minY + (size / 2))),
                        new Vector3(BorderWidth, BorderHeight, size), material));
                }

                // 행 0 이 위쪽(y 가 큰 쪽)이라 다음 행은 이 존의 아래(minY) 변에 닿는다.
                if (ZoneLayout.IdAt(column, row + 1) is var south and not 0)
                {
                    var material = ZoneLayout.IsSameProcess(zoneId, south) ? sameProcess : crossProcess;
                    world.AddChild(Strip(new Vector3(minX + (size / 2), BorderY, -minY),
                        new Vector3(size, BorderHeight, BorderWidth), material));
                }
            }
        }

        var fence = new StandardMaterial3D { AlbedoColor = new Color("#5a4a3a"), Roughness = FenceRoughness };
        var alongX = new Vector3(width, FenceHeight, FenceThickness);
        var alongZ = new Vector3(FenceThickness, FenceHeight, depth);
        world.AddChild(Strip(new Vector3(width / 2, FenceY, 0), alongX, fence));
        world.AddChild(Strip(new Vector3(width / 2, FenceY, -depth), alongX, fence));
        world.AddChild(Strip(new Vector3(0, FenceY, -depth / 2), alongZ, fence));
        world.AddChild(Strip(new Vector3(width, FenceY, -depth / 2), alongZ, fence));

        AddTrainingAreas(world);
        AddProps(world, models);
        AddTrees(world, models, width, depth);
    }

    /// <summary>훈련장(Shared/Data/training_areas.csv): 안에서 맞으면 쓰러지지 않는 자리라 바닥 색으로 가린다.</summary>
    private static void AddTrainingAreas(Node3D world)
    {
        foreach (var area in GameData.Instance.TrainingAreaTable.All)
        {
            var center = ToWorld(ZoneLayout.MinXOf(area.Zone) + area.X, ZoneLayout.MinYOf(area.Zone) + area.Y);
            world.AddChild(new MeshInstance3D
            {
                Mesh = new PlaneMesh
                {
                    Size = new Vector2((area.HalfWidth + area.HalfWidth) * WorldScale,
                        (area.HalfHeight + area.HalfHeight) * WorldScale),
                },
                MaterialOverride = new StandardMaterial3D { AlbedoColor = s_trainingFloorColor, Roughness = 1 },
                Position = center + new Vector3(0, TrainingFloorY, 0),
            });
            world.AddChild(FloorText("훈련장", ZoneInfoFontSize,
                center + new Vector3(0, TrainingFloorY + FloorTextLift, 0)));
        }
    }

    private static Label3D FloorText(string text, Int32 size, Vector3 position) => new()
    {
        Text = text,
        Font = UiKit.Font,
        FontSize = size,
        PixelSize = FloorTextPixelSize,
        Modulate = s_floorTextColor,
        OutlineSize = 0,
        RotationDegrees = s_floorTextRotationDegrees,
        Position = position,
        DoubleSided = false,
    };

    private static MeshInstance3D Strip(Vector3 position, Vector3 size, Material material) => new()
    {
        Mesh = new BoxMesh { Size = size },
        MaterialOverride = material,
        Position = position,
    };

    private static readonly string[] s_tallTrees = ["tree_pine", "tree_pine", "tree_oak", "tree_birch"];

    /// <summary>자리는 Shared/Data/props.csv(Tools/ZoneLayout/build-layout.mjs 가 무리 자리와 같이 만든다).</summary>
    private static void AddProps(Node3D world, ModelLibrary models)
    {
        foreach (var placement in GameData.Instance.PropTable.All)
        {
            var prop = models.CreateProp(placement.Model);
            prop.Position = ToWorld(ZoneLayout.MinXOf(placement.Zone) + placement.X,
                ZoneLayout.MinYOf(placement.Zone) + placement.Y);
            prop.RotationDegrees = new Vector3(0, placement.Angle, 0);
            world.AddChild(prop);
        }
    }

    /// <summary>
    /// 고정 시드라 창을 여러 개 띄워도 같은 자리에 선다. 큰 나무는 울타리 바깥에만 둔다: 비스듬히 보는 카메라라 안에 있으면 유닛과 칸을 가린다.
    /// </summary>
    private static void AddTrees(Node3D world, ModelLibrary models, float width, float depth)
    {
        var random = new Random(7);
        void Put(string model, Vector3 position)
        {
            var prop = models.CreateProp(model);
            prop.Position = position;
            prop.Rotation = new Vector3(0, (float)random.NextDouble() * Mathf.Tau, 0);
            world.AddChild(prop);
        }

        const float spacing = 8f;
        void Edge(Vector3 from, Vector3 along, Vector3 outward, float length)
        {
            for (var distance = (float)random.NextDouble() * spacing; distance < length;
                distance += spacing * (TreeSpacingMin + ((float)random.NextDouble() * TreeSpacingJitter)))
            {
                Put(s_tallTrees[random.Next(s_tallTrees.Length)], from + (along * distance)
                    + (outward * (TreeOutwardMin + ((float)random.NextDouble() * TreeOutwardJitter))));
            }
        }

        // 아래(화면 앞)
        Edge(Vector3.Zero, Vector3.Right, Vector3.Back, width);
        // 위(화면 안쪽)
        Edge(new Vector3(0, 0, -depth), Vector3.Right, Vector3.Forward, width);
        // 왼쪽
        Edge(Vector3.Zero, Vector3.Forward, Vector3.Left, depth);
        // 오른쪽
        Edge(new Vector3(width, 0, 0), Vector3.Forward, Vector3.Right, depth);
    }
}
