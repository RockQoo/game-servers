using System.Globalization;
using System.Text;

namespace GameClient.Net;

/// <summary>데이터 표 한 줄. <c>GameData.Instance.Get&lt;TRow&gt;(key)</c>로 찾는 열(id)을 밝힌다. 행 타입 하나 = 표 하나.</summary>
public interface IDataRow
{
    uint Key { get; }
}

/// <summary>
/// 첫 줄이 열 이름인 CSV 표(<c>Shared/Data/*.csv</c>). 서버 <c>Core::CsvFile</c>과 같은 규칙이다: # 줄·빈 줄 건너뜀, "..." 안 쉼표,
/// "" = ", 맨 앞 BOM 제거, <b>열은 이름으로 찾고 모르는 열은 무시</b>(서버·클라이언트가 같은 파일을 읽어 서로 안 쓰는 열이 섞여 있다).
/// <b>틀린 데이터는 던진다</b>(<see cref="InvalidDataException"/>, 메시지에 "파일:줄 열") -- 읽은 데까지만 쓰고 뜨지 않는다.
/// Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed class CsvTable
{
    private readonly string[] columns_;

    private CsvTable(string name, string[] columns, List<Row> rows)
    {
        Name = name;
        columns_ = columns;
        Rows = rows;
    }

    public string Name { get; }

    public IReadOnlyList<Row> Rows { get; }

    public static CsvTable Load(string path)
    {
        if (!File.Exists(path))
        {
            throw new InvalidDataException($"데이터 파일이 없다: {path}");
        }

        return Parse(File.ReadAllText(path, Encoding.UTF8), Path.GetFileName(path));
    }

    public static CsvTable Parse(string text, string name)
    {
        string[]? columns = null;
        var rows = new List<Row>();
        var lineNumber = 0;
        foreach (var raw in text.TrimStart('﻿').Split('\n'))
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

            if (cells.Length != columns.Length)
            {
                throw new InvalidDataException($"{name}:{lineNumber} 칸 수 {cells.Length} 가 열 수 {columns.Length} 와 다르다");
            }

            rows.Add(new Row(name, columns, cells, lineNumber));
        }

        return new CsvTable(name, columns ?? [], rows);
    }

    public bool HasColumn(string column) => Array.IndexOf(columns_, column) >= 0;

    /// <summary>표의 한 줄. 값을 꺼낼 때 틀리면 "파일:줄 열" 과 함께 던진다.</summary>
    public sealed class Row(string file, string[] columns, string[] cells, int line)
    {
        public int Line => line;

        public string Where(string column) => $"{file}:{line} {column}";

        public string Text(string column)
        {
            var index = Array.IndexOf(columns, column);
            return index >= 0 ? cells[index] : throw new InvalidDataException($"{Where(column)} 열이 없다");
        }

        public int Int(string column, int min, int max)
        {
            var text = Text(column);
            if (!int.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value))
            {
                throw new InvalidDataException($"{Where(column)} 정수가 아니다: '{text}'");
            }

            return value >= min && value <= max ? value : throw new InvalidDataException($"{Where(column)} {value} 은 {min}~{max} 밖이다");
        }

        public float Float(string column, float min, float max)
        {
            var text = Text(column);
            if (!float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var value) || !float.IsFinite(value))
            {
                throw new InvalidDataException($"{Where(column)} 실수가 아니다: '{text}'");
            }

            return value >= min && value <= max ? value : throw new InvalidDataException($"{Where(column)} {value} 은 {min}~{max} 밖이다");
        }
    }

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
