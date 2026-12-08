namespace GameClient.Net;

// 행 ZoneLayout.Zone 과 ZoneTable 읽기는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs). 여기는 훅만.

/// <summary>
/// 서버(ZoneServer <c>ZoneTable</c>)와 같은 파일·같은 규칙이라 화면의 경계와 실제 핸드오프 지점이 어긋나지 않는다.
/// 좌표 셈은 <see cref="ZoneLayout"/>.
/// </summary>
public sealed partial class ZoneTable
{
    private uint[,] grid_ = new uint[0, 0];

    /// <summary>모든 존이 같다.</summary>
    public float ZoneSize { get; private set; }

    public int Columns { get; private set; }

    public int GridRows { get; private set; }

    /// <summary>존 id 오름차순.</summary>
    public IReadOnlyList<uint> Ids { get; private set; } = [];

    /// <summary>행 0이 위쪽이라 y가 큰 쪽이 행 0 이다. 월드 밖 좌표는 가장 가까운 칸.</summary>
    public uint ZoneIdOf(float x, float y)
    {
        var column = Math.Clamp((int)(x / ZoneSize), 0, Columns - 1);
        var row = Math.Clamp(GridRows - 1 - (int)(y / ZoneSize), 0, GridRows - 1);
        return grid_[column, row];
    }

    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var zone = rows_[index];
            for (var other = 0; other < index; other++)
            {
                if (rows_[other].Column == zone.Column && rows_[other].Row == zone.Row)
                {
                    throw new InvalidDataException($"{Where(index, "column")} 칸 ({zone.Column},{zone.Row}) 에 존 {rows_[other].Id} 이 이미 있다");
                }
            }

            if (index > 0 && zone.Size != rows_[0].Size)
            {
                throw new InvalidDataException($"{Where(index, "size")} 한 변 {zone.Size} 이 다른 존의 {rows_[0].Size} 와 다르다");
            }

            if (zone.Size % ZoneLayout.AoiCellSize != 0f)
            {
                throw new InvalidDataException($"{Where(index, "size")} 한 변 {zone.Size} 이 시야 칸 {ZoneLayout.AoiCellSize} 의 배수가 아니다");
            }
        }

        if (rows_.Count == 0)
        {
            throw new InvalidDataException($"{Name} 에 존이 하나도 없다");
        }

        var columns = rows_.Max(zone => zone.Column) + 1;
        var gridRows = rows_.Max(zone => zone.Row) + 1;
        if (rows_.Count != columns * gridRows)
        {
            throw new InvalidDataException($"{Name} 격자 {columns}x{gridRows} 에 빈 칸이 있다(존 {rows_.Count}개)");
        }

        grid_ = new uint[columns, gridRows];
        foreach (var zone in rows_)
        {
            grid_[zone.Column, zone.Row] = zone.Id;
        }

        ZoneSize = rows_[0].Size;
        Columns = columns;
        GridRows = gridRows;
        Ids = [.. byKey_.Keys.Order()];
    }
}

/// <summary>전역 <c>GameData</c>의 <see cref="ZoneTable"/>을 본다: <c>GameData.Load</c> 전에 부르면 던진다.</summary>
public static partial class ZoneLayout
{
    private static ZoneTable Table => GameData.Instance.ZoneTable;

    public static float ZoneSize => Table.ZoneSize;
    public static int ZonesPerRow => Table.Columns;
    public static int ZoneRows => Table.GridRows;
    public static int ZoneCount => Table.All.Count;
    public static float WorldMaxX => ZoneSize * ZonesPerRow;
    public static float WorldMaxY => ZoneSize * ZoneRows;

    /// <summary>존 id 오름차순.</summary>
    public static IReadOnlyList<uint> Ids => Table.Ids;

    public static bool IsValid(uint zoneId) => Table.Find(zoneId) is not null;

    /// <summary>모르는 존이면 번호.</summary>
    public static string NameOf(uint zoneId) => Table.Find(zoneId) is { } zone ? zone.Name : $"존 {zoneId}";

    /// <summary>행 0이 위쪽이라 y가 큰 쪽이 행 0 이다. 월드 밖 좌표는 가장 가까운 칸.</summary>
    public static uint ZoneIdOf(float x, float y) => Table.ZoneIdOf(x, y);

    public static (int Column, int Row) CellOf(uint zoneId)
    {
        var zone = Table.Rows[zoneId];
        return (zone.Column, zone.Row);
    }

    public static float MinXOf(uint zoneId) => CellOf(zoneId).Column * ZoneSize;

    public static float MinYOf(uint zoneId) => (ZoneRows - 1 - CellOf(zoneId).Row) * ZoneSize;

    public static (float X, float Y) CenterOf(uint zoneId) =>
        (MinXOf(zoneId) + (ZoneSize * 0.5f), MinYOf(zoneId) + (ZoneSize * 0.5f));

    /// <summary>
    /// README 의 기본 실행 배치(<c>ZoneServer.exe 1,2</c> / <c>ZoneServer.exe 3,4</c>)를 가정한다: 가로 이동은 같은 프로세스 안, 세로 이동은 프로세스를 넘는 핸드오프다.
    /// </summary>
    public static string ProcessOf(uint zoneId) => CellOf(zoneId).Row == 0 ? "ZoneServer A" : "ZoneServer B";
}
