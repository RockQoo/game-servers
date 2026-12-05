using System.Globalization;
using System.Text;
using Godot;

namespace GameClient.Game;

/// <summary>몬스터 한 종류의 화면 정보(monsters.csv 의 클라이언트 열).</summary>
public readonly record struct MonsterLook(byte Id, string Name, string Model, float Height);

/// <summary>
/// 저장소 <c>Data/monsters.csv</c>. <b>서버(ZoneServer <c>MonsterTable</c>)와 같은 파일</b>을 읽는다 -- 서버는 수치를, 클라이언트는
/// 이름·모델·키를 쓰고, 출현 통지의 variant(= id 열) 하나로 둘이 맞물린다. 몬스터를 늘리면 이 파일에 한 줄 더하면 된다.
/// 열은 이름으로 찾고 모르는 열은 무시한다(서버 쪽 <c>Core::CsvFile</c>과 같은 규칙: # 줄·빈 줄 건너뜀, "..." 안 쉼표, "" = ").
/// </summary>
public sealed class MonsterTable
{
    private readonly Dictionary<byte, MonsterLook> looks_ = [];

    /// <summary>
    /// 클라이언트 프로젝트(<c>Client/</c>) 옆의 <c>Data/</c>. Godot 의 res:// 밖이라 절대 경로로 연다 -- 저장소에서 바로 띄우는
    /// 확인용 클라이언트라 내보내기(export)는 생각하지 않는다.
    /// </summary>
    public static string DefaultPath =>
        Path.GetFullPath(Path.Combine(ProjectSettings.GlobalizePath("res://"), "..", "Data", "monsters.csv"));

    public int Count => looks_.Count;

    /// <summary>파일을 못 읽거나 틀린 줄이 있으면 오류를 남기고 읽은 데까지만 쓴다(화면은 이름 대신 번호, 모델 대신 분홍 상자).</summary>
    public static MonsterTable Load(string path)
    {
        var table = new MonsterTable();
        if (!File.Exists(path))
        {
            GD.PushError($"몬스터 테이블이 없다: {path}");
            return table;
        }

        string[]? columns = null;
        var lineNumber = 0;
        foreach (var raw in File.ReadLines(path, Encoding.UTF8))
        {
            ++lineNumber;
            var line = raw.Trim();
            if (line.Length == 0 || line[0] == '#')
            {
                continue;
            }

            var cells = Split(line);
            if (columns is null)
            {
                columns = cells;
                continue;
            }

            try
            {
                string Cell(string column)
                {
                    var index = Array.IndexOf(columns, column);
                    return index >= 0 && index < cells.Length ? cells[index] : throw new FormatException($"'{column}' 열이 없다");
                }

                var id = byte.Parse(Cell("id"), CultureInfo.InvariantCulture);
                table.looks_[id] = new MonsterLook(id, Cell("name"), Cell("model"),
                    float.Parse(Cell("height"), CultureInfo.InvariantCulture));
            }
            catch (Exception ex) when (ex is FormatException or OverflowException)
            {
                GD.PushError($"monsters.csv:{lineNumber} 읽지 못함: {ex.Message}");
            }
        }

        return table;
    }

    /// <summary>모르는 id 는 번호를 이름으로, 빈 모델(분홍 상자)로 돌려준다 -- 서버가 csv 보다 새 종류를 보낸 경우.</summary>
    public MonsterLook Find(byte id) =>
        looks_.TryGetValue(id, out var look) ? look : new MonsterLook(id, $"몬스터 #{id}", string.Empty, 1.5f);

    private static string[] Split(string line)
    {
        var cells = new List<string>();
        var cell = new StringBuilder();
        var quoted = false;
        for (var i = 0; i < line.Length; i++)
        {
            var c = line[i];
            if (quoted)
            {
                if (c == '"' && i + 1 < line.Length && line[i + 1] == '"')
                {
                    cell.Append('"');
                    i++;
                }
                else if (c == '"')
                {
                    quoted = false;
                }
                else
                {
                    cell.Append(c);
                }
            }
            else if (c == '"')
            {
                quoted = true;
            }
            else if (c == ',')
            {
                cells.Add(cell.ToString().Trim());
                cell.Clear();
            }
            else
            {
                cell.Append(c);
            }
        }

        cells.Add(cell.ToString().Trim());
        return [.. cells];
    }
}
