using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 시야 격자(F3). 서버 <c>AoiGrid</c>는 존 원점에서 자르지만 존 한 변이 <see cref="CellSize"/>의 배수라 월드 좌표로 바로 잘라도 같은 칸이다.
/// 내 칸·Near 3x3·Far 5x5 를 칠하고 존 경계 너머 칸도 칠한다(고스트로 보인다, 서버 <c>ghost.route = off</c> 면 비어 보인다).
/// 내 칸은 서버가 확인한 좌표로 정한다(서버가 격자에 넣는 값이 그것이다).
/// </summary>
public partial class AoiOverlay : Node3D
{
    public const float CellSize = ZoneLayout.AoiCellSize;

    // 5x5
    private const Int32 FarRadius = 2;
    // 서버 단위
    private const float DashLength = 1.2f;
    private const float GapLength = 0.8f;
    private const float LineWidth = 0.25f;
    private static readonly Color s_gridColor = new(1, 1, 1, 0.35f);
    // 미터. 칸 색 위에 점선을 그린다
    private const float CellLift = 0.015f;
    private const float GridLift = 0.02f;

    private static readonly Color s_selfColor = new(0.95f, 0.25f, 0.25f, 0.30f);
    private static readonly Color s_nearColor = new(1.00f, 0.85f, 0.25f, 0.22f);
    private static readonly Color s_farColor = new(0.35f, 0.65f, 1.00f, 0.16f);

    private readonly float _scale;
    private readonly MeshInstance3D[,] _cells = new MeshInstance3D[(FarRadius * 2) + 1, (FarRadius * 2) + 1];
    private (Int32 Column, Int32 Row)? _shown;

    /// <param name="scale">서버 좌표 1 = scale 미터(<c>WorldScreen</c>와 같은 값).</param>
    public AoiOverlay(float scale)
    {
        _scale = scale;
        AddChild(new MeshInstance3D
        {
            Mesh = BuildDashedGrid(),
            MaterialOverride = Unshaded(s_gridColor)
        });

        var quad = new PlaneMesh { Size = new Vector2(CellSize * scale, CellSize * scale) };
        for (var dy = -FarRadius; dy <= FarRadius; dy++)
        {
            for (var dx = -FarRadius; dx <= FarRadius; dx++)
            {
                var ring = Math.Max(Math.Abs(dx), Math.Abs(dy));
                var cell = new MeshInstance3D
                {
                    Mesh = quad,
                    MaterialOverride = Unshaded(ring switch { 0 => s_selfColor, 1 => s_nearColor, _ => s_farColor }),
                    Visible = false,
                };
                _cells[dy + FarRadius, dx + FarRadius] = cell;
                AddChild(cell);
            }
        }
    }

    public void Follow(float x, float y)
    {
        var column = (Int32)MathF.Floor(x / CellSize);
        var row = (Int32)MathF.Floor(y / CellSize);
        if (_shown == (column, row))
        {
            return;
        }

        _shown = (column, row);
        for (var dy = -FarRadius; dy <= FarRadius; dy++)
        {
            for (var dx = -FarRadius; dx <= FarRadius; dx++)
            {
                var cellX = (column + dx) * CellSize;
                var cellY = (row + dy) * CellSize;
                var isInWorld = cellX >= 0 && cellX < ZoneLayout.WorldMaxX
                    && cellY >= 0 && cellY < ZoneLayout.WorldMaxY;
                var cell = _cells[dy + FarRadius, dx + FarRadius];
                cell.Visible = isInWorld;
                cell.Position = ToWorld(cellX + (CellSize / 2), cellY + (CellSize / 2)) + new Vector3(0, CellLift, 0);
            }
        }
    }

    private Vector3 ToWorld(float x, float y) => new(x * _scale, 0, -y * _scale);

    private ArrayMesh BuildDashedGrid()
    {
        List<Vector3> vertices = [];
        var half = LineWidth / 2;

        void AddDash(float x0, float y0, float x1, float y1)
        {
            var (minX, maxX) = x0 == x1 ? (x0 - half, x0 + half) : (x0, x1);
            var (minY, maxY) = y0 == y1 ? (y0 - half, y0 + half) : (y0, y1);
            var a = ToWorld(minX, minY);
            var b = ToWorld(maxX, minY);
            var c = ToWorld(maxX, maxY);
            var d = ToWorld(minX, maxY);
            foreach (var vertex in new[] { a, b, c, a, c, d })
            {
                vertices.Add(vertex + new Vector3(0, GridLift, 0));
            }
        }

        var columns = (Int32)(ZoneLayout.WorldMaxX / CellSize);
        var rows = (Int32)(ZoneLayout.WorldMaxY / CellSize);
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
        arrays.Resize((Int32)Mesh.ArrayType.Max);
        arrays[(Int32)Mesh.ArrayType.Vertex] = vertices.ToArray();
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
