using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 바닥에 시야(AOI) 격자를 그린다(F3로 켜고 끔). 서버 <c>AoiGrid</c>와 같은 칸이다: 존마다 존 원점에서 <see cref="CellSize"/>
/// 단위로 자르고 존 한 변이 그 배수라, 월드 전체에서 칸 경계가 25의 배수에 놓인다.
///
/// <para>
/// 칠하는 것: 내 칸(빨강), 둘레 3x3 = Near(노랑, 이동 틱마다·공격·피격까지), 그 바깥 5x5 테두리 = Far(파랑, 이동은
/// 몇 틱에 한 번·죽음·부활만). 서버 <c>AoiGrid</c>의 두 단계와 같다. 서버 시야는 존 경계를 넘지 않으므로 지금 존 밖 칸은 칠하지 않는다.
/// 내 칸은 서버가 확인한 좌표로 정한다(서버가 격자에 넣는 값이 그것이다).
/// </para>
/// </summary>
public partial class AoiOverlay : Node3D
{
    /// <summary>서버 <c>AoiGrid::kCellSize</c>.</summary>
    public const float CellSize = 25f;

    private const int FarRadius = 2;      // 5x5
    private const float DashLength = 1.2f; // 서버 단위
    private const float GapLength = 0.8f;
    private const float LineWidth = 0.25f;

    private static readonly Color SelfColor = new(0.95f, 0.25f, 0.25f, 0.30f);
    private static readonly Color NearColor = new(1.00f, 0.85f, 0.25f, 0.22f);
    private static readonly Color FarColor = new(0.35f, 0.65f, 1.00f, 0.16f);

    private readonly float scale_;
    private readonly MeshInstance3D[,] cells_ = new MeshInstance3D[(FarRadius * 2) + 1, (FarRadius * 2) + 1];
    private (int Column, int Row, uint ZoneId)? shown_;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    public AoiOverlay(float scale)
    {
        scale_ = scale;
        AddChild(new MeshInstance3D { Mesh = BuildDashedGrid(), MaterialOverride = Unshaded(new Color(1, 1, 1, 0.35f)) });

        var quad = new PlaneMesh { Size = new Vector2(CellSize * scale, CellSize * scale) };
        for (var dy = -FarRadius; dy <= FarRadius; dy++)
        {
            for (var dx = -FarRadius; dx <= FarRadius; dx++)
            {
                var ring = Math.Max(Math.Abs(dx), Math.Abs(dy));
                var cell = new MeshInstance3D
                {
                    Mesh = quad,
                    MaterialOverride = Unshaded(ring switch { 0 => SelfColor, 1 => NearColor, _ => FarColor }),
                    Visible = false,
                };
                cells_[dy + FarRadius, dx + FarRadius] = cell;
                AddChild(cell);
            }
        }
    }

    /// <summary>내 칸이나 존이 바뀌었을 때만 칠을 옮긴다.</summary>
    public void Follow(float x, float y, uint zoneId)
    {
        var column = (int)MathF.Floor(x / CellSize);
        var row = (int)MathF.Floor(y / CellSize);
        if (shown_ == (column, row, zoneId))
        {
            return;
        }

        shown_ = (column, row, zoneId);
        var valid = ZoneLayout.IsValid(zoneId);
        var zoneMinX = valid ? ZoneLayout.MinXOf(zoneId) : 0f;
        var zoneMinY = valid ? ZoneLayout.MinYOf(zoneId) : 0f;
        for (var dy = -FarRadius; dy <= FarRadius; dy++)
        {
            for (var dx = -FarRadius; dx <= FarRadius; dx++)
            {
                var cellX = (column + dx) * CellSize;
                var cellY = (row + dy) * CellSize;
                var inZone = valid
                    && cellX >= zoneMinX && cellX < zoneMinX + ZoneLayout.ZoneSize
                    && cellY >= zoneMinY && cellY < zoneMinY + ZoneLayout.ZoneSize;
                var cell = cells_[dy + FarRadius, dx + FarRadius];
                cell.Visible = inZone;
                cell.Position = ToWorld(cellX + (CellSize / 2), cellY + (CellSize / 2)) + new Vector3(0, 0.015f, 0);
            }
        }
    }

    private Vector3 ToWorld(float x, float y) => new(x * scale_, 0, -y * scale_);

    /// <summary>월드 전체의 칸 경계를 점선(얇은 사각형 조각)으로 한 메시에 담는다.</summary>
    private ArrayMesh BuildDashedGrid()
    {
        List<Vector3> vertices = [];
        var half = LineWidth / 2;

        void AddDash(float x0, float y0, float x1, float y1)
        {
            // 가로·세로 선분 하나를 선 굵기만큼 부풀린 바닥 위 사각형(삼각형 둘)으로.
            var (minX, maxX) = x0 == x1 ? (x0 - half, x0 + half) : (x0, x1);
            var (minY, maxY) = y0 == y1 ? (y0 - half, y0 + half) : (y0, y1);
            var a = ToWorld(minX, minY);
            var b = ToWorld(maxX, minY);
            var c = ToWorld(maxX, maxY);
            var d = ToWorld(minX, maxY);
            foreach (var vertex in new[] { a, b, c, a, c, d })
            {
                vertices.Add(vertex + new Vector3(0, 0.02f, 0));
            }
        }

        var columns = (int)(ZoneLayout.WorldMaxX / CellSize);
        var rows = (int)(ZoneLayout.WorldMaxY / CellSize);
        for (var i = 1; i < columns; i++)
        {
            for (var y = 0f; y < ZoneLayout.WorldMaxY; y += DashLength + GapLength)
            {
                AddDash(i * CellSize, y, i * CellSize, MathF.Min(y + DashLength, ZoneLayout.WorldMaxY));
            }
        }

        for (var i = 1; i < rows; i++)
        {
            for (var x = 0f; x < ZoneLayout.WorldMaxX; x += DashLength + GapLength)
            {
                AddDash(x, i * CellSize, MathF.Min(x + DashLength, ZoneLayout.WorldMaxX), i * CellSize);
            }
        }

        var arrays = new Godot.Collections.Array();
        arrays.Resize((int)Mesh.ArrayType.Max);
        arrays[(int)Mesh.ArrayType.Vertex] = vertices.ToArray();
        var mesh = new ArrayMesh();
        mesh.AddSurfaceFromArrays(Mesh.PrimitiveType.Triangles, arrays);
        return mesh;
    }

    private static StandardMaterial3D Unshaded(Color color) => new()
    {
        AlbedoColor = color,
        ShadingMode = BaseMaterial3D.ShadingModeEnum.Unshaded,
        Transparency = BaseMaterial3D.TransparencyEnum.Alpha,
        CullMode = BaseMaterial3D.CullModeEnum.Disabled,
        NoDepthTest = false,
    };
}
