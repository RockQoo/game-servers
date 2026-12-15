namespace GameClient.Net;

// 행 ZoneLayout.Zone 과 ZoneTable 읽기는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs). 여기는 훅만.

/// <summary>
/// 서버(ZoneServer <c>ZoneTable</c>)와 같은 파일·같은 규칙이라 화면의 경계와 실제 핸드오프 지점이 어긋나지 않는다.
/// 좌표 셈은 <see cref="ZoneLayout"/>.
/// </summary>
public sealed partial class ZoneTable
{
    // "#rrggbb"
    private const Int32 HexColorLength = 7;

    private UInt32[,] _cellZoneIds = new UInt32[0, 0];

    /// <summary>모든 존이 같다.</summary>
    public float ZoneSize { get; private set; }

    public Int32 Columns { get; private set; }

    public Int32 GridRows { get; private set; }

    /// <summary>존 id 오름차순.</summary>
    public IReadOnlyList<UInt32> Ids { get; private set; } = [];

    public UInt32 IdAt(Int32 column, Int32 row) => _cellZoneIds[column, row];

    /// <summary>행 0이 위쪽이라 y가 큰 쪽이 행 0 이다. 월드 밖 좌표는 가장 가까운 칸.</summary>
    public UInt32 ZoneIdOf(float x, float y)
    {
        var column = Math.Clamp((Int32)(x / ZoneSize), 0, Columns - 1);
        var row = Math.Clamp(GridRows - 1 - (Int32)(y / ZoneSize), 0, GridRows - 1);
        return _cellZoneIds[column, row];
    }

    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var zone = _rows[index];
            for (var other = 0; other < index; other++)
            {
                if (_rows[other].Column == zone.Column && _rows[other].Row == zone.Row)
                {
                    throw new InvalidDataException(
                        $"{Where(index, "column")} 칸 ({zone.Column},{zone.Row}) 에 존 {_rows[other].Id} 이 이미 있다");
                }
            }

            if (index > 0 && zone.Size != _rows[0].Size)
            {
                throw new InvalidDataException($"{Where(index, "size")} 한 변 {zone.Size} 이 다른 존의 {_rows[0].Size} 와 다르다");
            }

            if (!IsHexColor(zone.Ground))
            {
                throw new InvalidDataException($"{Where(index, "ground")} 바닥 색 {zone.Ground} 이 #rrggbb 가 아니다");
            }

            if (zone.Size % ZoneLayout.AoiCellSize != 0f)
            {
                throw new InvalidDataException(
                    $"{Where(index, "size")} 한 변 {zone.Size} 이 시야 칸 {ZoneLayout.AoiCellSize} 의 배수가 아니다");
            }
        }

        if (_rows.Count == 0)
        {
            throw new InvalidDataException($"{Name} 에 존이 하나도 없다");
        }

        var columns = _rows.Max(zone => zone.Column) + 1;
        var gridRows = _rows.Max(zone => zone.Row) + 1;
        if (_rows.Count != columns * gridRows)
        {
            throw new InvalidDataException($"{Name} 격자 {columns}x{gridRows} 에 빈 칸이 있다(존 {_rows.Count}개)");
        }

        _cellZoneIds = new UInt32[columns, gridRows];
        foreach (var zone in _rows)
        {
            _cellZoneIds[zone.Column, zone.Row] = zone.Id;
        }

        ZoneSize = _rows[0].Size;
        Columns = columns;
        GridRows = gridRows;
        Ids = [.. _byKey.Keys.Order()];
    }

    // 봇·테스트는 Godot 이 없어 Color.FromHtml 을 못 쓴다: 모양만 본다.
    private static bool IsHexColor(string text) =>
        text.Length == HexColorLength && text[0] == '#' && text.Skip(1).All(Uri.IsHexDigit);
}

/// <summary>전역 <c>GameData</c>의 <see cref="ZoneTable"/>을 본다: <c>GameData.Load</c> 전에 부르면 던진다.</summary>
public static partial class ZoneLayout
{
    private const float MidpointRatio = 0.5f;

    private static ZoneTable Table => GameData.Instance.ZoneTable;

    public static float ZoneSize => Table.ZoneSize;
    public static Int32 ZonesPerRow => Table.Columns;
    public static Int32 ZoneRows => Table.GridRows;
    public static Int32 ZoneCount => Table.All.Count;
    public static float WorldMaxX => ZoneSize * ZonesPerRow;
    public static float WorldMaxY => ZoneSize * ZoneRows;

    /// <summary>존 id 오름차순.</summary>
    public static IReadOnlyList<UInt32> Ids => Table.Ids;

    public static bool IsValid(UInt32 zoneId) => Table.Find(zoneId) is not null;

    /// <summary>모르는 존이면 번호.</summary>
    public static string NameOf(UInt32 zoneId) => Table.Find(zoneId) is { } zone ? zone.Name : $"존 {zoneId}";

    /// <summary>행 0이 위쪽이라 y가 큰 쪽이 행 0 이다. 월드 밖 좌표는 가장 가까운 칸.</summary>
    public static UInt32 ZoneIdOf(float x, float y) => Table.ZoneIdOf(x, y);

    public static (Int32 Column, Int32 Row) CellOf(UInt32 zoneId)
    {
        var zone = Table.Rows[zoneId];
        return (zone.Column, zone.Row);
    }

    public static float MinXOf(UInt32 zoneId) => CellOf(zoneId).Column * ZoneSize;

    public static float MinYOf(UInt32 zoneId) => (ZoneRows - 1 - CellOf(zoneId).Row) * ZoneSize;

    public static (float X, float Y) CenterOf(UInt32 zoneId) =>
        (MinXOf(zoneId) + (ZoneSize * MidpointRatio), MinYOf(zoneId) + (ZoneSize * MidpointRatio));

    /// <summary>기본 실행 배치(zones.csv server 열, Scripts/start-servers.ps1)의 ZoneServer 번호. 실제 담당은 서버 실행 인자라 다를 수
    /// 있다.</summary>
    public static Int32 ServerOf(UInt32 zoneId) => Table.Rows[zoneId].Server;

    /// <summary>바닥 색 #rrggbb(zones.csv ground).</summary>
    public static string GroundOf(UInt32 zoneId) => Table.Rows[zoneId].Ground;

    public static string ProcessOf(UInt32 zoneId) => $"ZoneServer {ServerOf(zoneId)}";

    /// <summary>두 존이 기본 배치에서 같은 프로세스인가(경계를 넘는 핸드오프가 프로세스 안인지 밖인지).</summary>
    public static bool IsSameProcess(UInt32 a, UInt32 b) => ServerOf(a) == ServerOf(b);

    /// <summary>열·행 칸의 존 id. 격자 밖이면 0.</summary>
    public static UInt32 IdAt(Int32 column, Int32 row) =>
        column < 0 || row < 0 || column >= ZonesPerRow || row >= ZoneRows ? 0 : Table.IdAt(column, row);
}
