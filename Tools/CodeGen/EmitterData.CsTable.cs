namespace CodeGen;

public static partial class EmitterData
{
    // ================= C# =================

    private static string CsType(ColumnInfo col, bool shouldWrapOptional = true)
    {
        var type = col.Kind switch
        {
            ColumnKind.Int or ColumnKind.Id => col.Prim!.Cs,
            ColumnKind.Float => "float",
            ColumnKind.String => "string",
            ColumnKind.Enum => col.Enum!.CsName!,
            _ => $"IReadOnlyList<{CsType(col.Item!)}>",
        };
        return shouldWrapOptional && col.Def.IsOptional ? type + "?" : type;
    }

    private static TableLangDef Cs(TableInfo table) => table.Def.Cs!;

    private static string CsPublic(TableInfo table) => Cs(table).SpecType ?? Cs(table).Row;

    public static string CsFile(DataModel model, SchemaFile file)
    {
        var tables = model.Tables.Where(t => t.Def.Cs is not null).ToList();
        var w = new Writer();
        w.Raw(Header(file));
        w.Line("using System.Globalization;");
        w.Line();
        w.Line("namespace GameClient.Net;");
        foreach (var table in tables)
        {
            w.Line();
            CsRow(w, table);
            w.Line();
            CsTableClass(w, table);
        }

        w.Line();
        CsGameData(w, tables);
        return w.ToString();
    }

    private static void CsRow(Writer w, TableInfo table)
    {
        var lang = Cs(table);
        var dot = lang.Row.IndexOf('.');
        var indent = 0;
        if (dot >= 0)
        {
            w.Line($"public static partial class {lang.Row[..dot]}");
            w.Line("{");
            indent = 1;
        }

        var name = dot >= 0 ? lang.Row[(dot + 1)..] : lang.Row;
        var cols = table.Columns.Where(c => c.IsInCs).ToList();
        CsDoc(w, indent,
            $"{table.Def.Csv} 한 줄(csv 그대로, 읽기 " +
            $"전용).{(lang.SpecType is { } spec ? $" 쓰는 곳은 공개 타입 {spec}(사람 코드가 이 행으로 만든다)." : "")}");
        foreach (var col in cols)
        {
            w.Line(indent, $"/// <param name=\"{col.CsField}\">{EscapeXml(OneLine(ColumnDoc(col)))}</param>");
        }

        w.Line(indent, $"public readonly partial record struct {name}(");
        for (var i = 0; i < cols.Count; i++)
        {
            w.Line(indent + 1, $"{CsType(cols[i])} {cols[i].CsField}{(i + 1 < cols.Count ? "," : $") : IDataRow")}");
        }

        w.Line(indent, "{");
        w.Line(indent + 1, $"uint IDataRow.Key => (uint){table.Key!.CsField};");
        w.Line(indent, "}");
        if (dot >= 0)
        {
            w.Line("}");
        }
    }

    private static void CsTableClass(Writer w, TableInfo table)
    {
        var lang = Cs(table);
        var row = lang.Row;
        var key = table.Key!;
        var cls = table.Def.Table;
        CsDoc(w, 0, $"Shared/Data/{table.Def.Csv}.{(table.Def.Doc is { } doc ? NewLine + doc : "")}");
        w.Line($"public sealed partial class {cls}");
        w.Line("{");
        w.Line(1, $"private readonly List<{row}> _rows = [];");
        w.Line(1, "private readonly List<int> _lines = [];");
        w.Line(1, $"private readonly Dictionary<uint, {row}> _byKey = [];");
        if (lang.SpecType is { } spec)
        {
            w.Line(1, $"private readonly List<{spec}> _specs = [];");
            w.Line(1, $"private readonly Dictionary<uint, {spec}> _specByKey = [];");
        }

        w.Line();
        w.Line(1, $"private {cls}(string name)");
        w.Line(1, "{");
        w.Line(2, "Name = name;");
        w.Line(1, "}");
        w.Line();
        w.Line(1, "/// <summary>파일 이름(오류 문구용).</summary>");
        w.Line(1, "public string Name { get; }");
        w.Line();
        CsTableLookups(w, table);
        w.Line();
        w.Line(1, $"/// <summary>\"{table.Def.Csv}:3 열\" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>");
        w.Line(1, "public string Where(int index, string column) => $\"{Name}:{_lines[index]} {column}\";");
        w.Line();
        var cols = table.Columns.Where(c => c.IsInCs).ToList();
        CsTableLoad(w, table, cols);
        if (table.HasHook(lang, "onLoaded"))
        {
            w.Line();
            w.Line(1, "/// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>");
            w.Line(1, "private partial void OnLoaded(CsvTable table);");
        }

        if (lang.SpecType is { } added)
        {
            w.Line();
            w.Line(1, "/// <summary>사람 코드가 공개 타입을 채운다(key 는 IDataRow.Key).</summary>");
            w.Line(1, $"private void AddSpec({added} spec)");
            w.Line(1, "{");
            w.Line(2, "_specs.Add(spec);");
            w.Line(2, "_specByKey[((IDataRow)spec).Key] = spec;");
            w.Line(1, "}");
        }
        else
        {
            w.Line();
            w.Line(1, "/// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>");
            w.Line(1, $"private void Replace(int index, {row} row)");
            w.Line(1, "{");
            w.Line(2, "_rows[index] = row;");
            w.Line(2, $"_byKey[(uint)row.{key.CsField}] = row;");
            w.Line(1, "}");
        }

        foreach (var col in cols.Where(c => c.Kind is ColumnKind.Enum or ColumnKind.List))
        {
            w.Line();
            CsReader(w, table, col);
        }

        w.Line("}");
    }

    private static void CsTableLookups(Writer w, TableInfo table)
    {
        var lang = Cs(table);
        var row = lang.Row;
        if (lang.SpecType is { } specType)
        {
            w.Line(1,
                $"/// <summary>공개 타입 {specType}(사람 코드가 OnLoaded 에서 <see cref=\"AddSpec\"/>으로 채운다), 채운 순서.</summary>");
            w.Line(1, $"public IReadOnlyList<{specType}> All => _specs;");
            w.Line();
            w.Line(1, "/// <summary>key → 공개 타입. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>");
            w.Line(1, $"public IReadOnlyDictionary<uint, {specType}> Rows => _specByKey;");
            w.Line();
            w.Line(1, "/// <summary>key → csv 행.</summary>");
            w.Line(1, $"public IReadOnlyDictionary<uint, {row}> RowsByKey => _byKey;");
            w.Line();
            w.Line(1, $"public {specType}? Find(uint key) => _specByKey.TryGetValue(key, out var spec) ? spec : null;");
            w.Line();
            w.Line(1, $"public {row}? FindRow(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;");
        }
        else
        {
            w.Line(1, "/// <summary>행(csv 줄 순서).</summary>");
            w.Line(1, $"public IReadOnlyList<{row}> All => _rows;");
            w.Line();
            w.Line(1, "/// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>");
            w.Line(1, $"public IReadOnlyDictionary<uint, {row}> Rows => _byKey;");
            w.Line();
            w.Line(1, $"public {row}? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;");
        }
    }

    private static void CsTableLoad(Writer w, TableInfo table, List<ColumnInfo> cols)
    {
        var lang = Cs(table);
        var row = lang.Row;
        var key = table.Key!;
        var cls = table.Def.Table;
        w.Line(1,
            $"/// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침" +
            $"{(table.HasHook(lang, "onLoaded") ? " → OnLoaded(사람 코드)" : "")}. " +
            $"틀리면 \"파일:줄 열\" 과 함께 던진다.</summary>");
        w.Line(1, $"public static {cls} Load(CsvTable table)");
        w.Line(1, "{");
        w.Line(2, $"var result = new {cls}(table.Name);");
        foreach (var col in cols.Where(c => c.With is not null && string.CompareOrdinal(c.Name, c.With!.Name) < 0))
        {
            w.Line(2, $"if (table.HasColumn({CsString(col.Name)}) != table.HasColumn({CsString(col.With!.Name)}))");
            w.Line(2, "{");
            w.Line(Indent3,
                $"throw new InvalidDataException($\"{{table.Name}} {CsInterp(col.Label)} 열은 " +
                $"{CsInterp(col.Name)}·{CsInterp(col.With.Name)} 를 같이 둔다(하나만 있다)\");");
            w.Line(2, "}");
            w.Line();
        }

        w.Line(2, "foreach (var line in table.Rows)");
        w.Line(2, "{");
        w.Line(Indent3, $"var row = new {row}(");
        for (var i = 0; i < cols.Count; i++)
        {
            w.Line(Indent4, $"{CsValue(table, cols[i])}{(i + 1 < cols.Count ? "," : ");")}");
        }

        w.Line(Indent3, $"if (!result._byKey.TryAdd((uint)row.{key.CsField}, row))");
        w.Line(Indent3, "{");
        var dup = CsInterp(table.KeyDup).Replace("{{}}", "{" + CsFormatValue(key, $"row.{key.CsField}") + "}");
        w.Line(Indent4, $"throw new InvalidDataException($\"{{line.Where({CsString(key.Name)})}} {dup}\");");
        w.Line(Indent3, "}");
        w.Line();
        w.Line(Indent3, "result._rows.Add(row);");
        w.Line(Indent3, "result._lines.Add(line.Line);");
        w.Line(2, "}");
        w.Line();
        if (table.HasHook(lang, "onLoaded"))
        {
            w.Line(2, "result.OnLoaded(table);");
        }

        w.Line(2, "return result;");
        w.Line(1, "}");
    }

    private static string CsValue(TableInfo table, ColumnInfo col)
    {
        var column = CsString(col.Name);
        var parse = CsParse(table, col);
        if (col.Def.IsOptional)
        {
            var has = $"(table.HasColumn({column}) && line.Text({column}).Length > 0)";
            if (col.With is { } with)
            {
                has += $" || (table.HasColumn({CsString(with.Name)}) && line.Text({CsString(with.Name)}).Length > 0)";
            }

            return $"{has} ? ({CsType(col)}){parse} : null";
        }

        var value = parse;
        if (col.Empty is { } emptyValue)
        {
            value = $"line.Text({column}).Length == 0 ? {CsLiteral(col, emptyValue)} : {value}";
        }

        if (col.Default is { } defaultValue)
        {
            value = $"!table.HasColumn({column}) ? {CsLiteral(col, defaultValue)} : {value}";
        }

        return value;
    }

    private static string CsParse(TableInfo table, ColumnInfo col)
    {
        var column = CsString(col.Name);
        return col.Kind switch
        {
            ColumnKind.Int or ColumnKind.Id => (col.Prim!.Cs == "int" ? "" : $"({col.Prim.Cs})")
                + $"line.Int({column}, {CsBound(col.Min!, false)}, {CsBound(col.Max!, false)})",
            ColumnKind.Float => $"line.Float({column}, {CsBound(col.Min!, true)}, {CsBound(col.Max!, true)})",
            ColumnKind.String => $"line.Text({column})",
            _ => $"{ReaderName(table, col)}(line)",
        };
    }

    private static string CsLiteral(ColumnInfo col, string value) => col.Kind switch
    {
        ColumnKind.Int or ColumnKind.Id => (col.Prim!.Cs == "int" ? "" : $"({col.Prim.Cs})") + value,
        ColumnKind.Float => FloatText(value),
        ColumnKind.Enum => $"{col.Enum!.CsName}.{value}",
        _ => CsString(value),
    };

    private static string CsFormatValue(ColumnInfo col, string expr) =>
        col.Kind == ColumnKind.Enum ? $"(int){expr}" : expr;

    // C# 보간 문자열 안 범위: 숫자는 글자 그대로, 상수는 {상수}.
    private static string InterpBound(Bound bound) => bound.Const is { } c ? "{" + c.CsQualified + "}" : bound.Text;

    private static string CsBound(Bound bound, bool isFloat) => bound.Const is { } c
        ? c.CsQualified
        : isFloat ? FloatText(bound.Text) : IntText((Int64)bound.Value, isCpp: false);

    private static void CsReader(Writer w, TableInfo table, ColumnInfo col)
    {
        var name = ReaderName(table, col);
        var column = CsString(col.Name);
        if (col.Kind == ColumnKind.Enum && col.Names != EnumNames.Number)
        {
            var values = EnumTexts(col, isCs: true);
            var type = CsType(col, shouldWrapOptional: false);
            var list = string.Join("·", values.Select(v => v.Text));
            w.Line(1, $"// {col.Name}: {list}");
            w.Line(1, $"private static {type} {name}(CsvTable.Row line) => line.Text({column}) switch");
            w.Line(1, "{");
            foreach (var (text, value) in values)
            {
                w.Line(2, $"{CsString(text)} => {type}.{value},");
            }

            w.Line(2,
                $"var text => throw new InvalidDataException($\"{{line.Where({column})}} 모르는 {CsInterp(col.Label)}: " +
                $"'{{text}}'({CsInterp(list)})\"),");
            w.Line(1, "};");
            return;
        }

        if (col.Kind == ColumnKind.Enum)
        {
            var type = CsType(col, shouldWrapOptional: false);
            var values = col.Enum!.Values.Where(v => v.IsInCs && v.Value >= col.Min!.Value && v.Value <= col.Max!.Value)
                .Select(v => v.Value).ToList();
            w.Line(1, $"// {col.Name}: 숫자({col.Enum.Name} 값)");
            w.Line(1, $"private static {type} {name}(CsvTable.Row line)");
            w.Line(1, "{");
            w.Line(2, $"var value = line.Int({column}, {CsBound(col.Min!, false)}, {CsBound(col.Max!, false)});");
            w.Line(2, $"return value is {string.Join(" or ", values)}");
            w.Line(Indent3, $"? ({type})value");
            w.Line(Indent3,
                $": throw new InvalidDataException($\"{{line.Where({column})}} 코드에 없는 {CsInterp(col.Label)} " +
                $"{{value}}({col.Enum.CsName} 에 먼저 더한다)\");");
            w.Line(1, "}");
            return;
        }

        var item = col.Item!;
        var itemType = CsType(item);
        var word = item.Kind == ColumnKind.Id ? $"{col.Label} id 가" : $"{col.Label} 값이";
        var min = CsBound(item.Min!, false);
        var max = CsBound(item.Max!, false);
        var minCount = CsBound(col.MinCount!, false);
        var maxCount = CsBound(col.MaxCount!, false);
        w.Line(1, $"// {col.Name}: | 로 구분한 목록");
        w.Line(1, $"private static IReadOnlyList<{itemType}> {name}(CsvTable.Row line)");
        w.Line(1, "{");
        w.Line(2, $"var items = new List<{itemType}>();");
        // 빈 칸 = 0개(C++ views::split 과 같다). string.Split 은 빈 문자열에서 빈 조각 하나를 낸다.
        w.Line(2, $"var text = line.Text({column});");
        w.Line(2, "foreach (var part in text.Length == 0 ? [] : text.Split('|'))");
        w.Line(2, "{");
        w.Line(Indent3,
            $"if (!int.TryParse(part, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value) || value < " +
            $"{min} || value > {max})");
        w.Line(Indent3, "{");
        w.Line(Indent4,
            $"throw new InvalidDataException($\"{{line.Where({column})}} {CsInterp(word)} 아니다: " +
            $"'{{part}}'({InterpBound(item.Min!)}~{InterpBound(item.Max!)} 를 | 로 구분)\");");
        w.Line(Indent3, "}");
        w.Line();
        w.Line(Indent3, $"var item = ({itemType})value;");
        if (col.Def.IsUnique)
        {
            w.Line(Indent3, "if (items.Contains(item))");
            w.Line(Indent3, "{");
            w.Line(Indent4,
                $"throw new InvalidDataException($\"{{line.Where({column})}} {CsInterp(col.Label)} {{value}} 가 두 번 " +
                $"있다\");");
            w.Line(Indent3, "}");
            w.Line();
        }

        w.Line(Indent3, "items.Add(item);");
        w.Line(2, "}");
        w.Line();
        w.Line(2, $"if (items.Count < {minCount} || items.Count > {maxCount})");
        w.Line(2, "{");
        w.Line(Indent3,
            $"throw new InvalidDataException($\"{{line.Where({column})}} {CsInterp(Josa(col.Label, "은", "는"))} " +
            $"{InterpBound(col.MinCount!)}~{InterpBound(col.MaxCount!)}개다: {{items.Count}}개\");");
        w.Line(2, "}");
        w.Line();
        w.Line(2, "return items;");
        w.Line(1, "}");
    }
}
