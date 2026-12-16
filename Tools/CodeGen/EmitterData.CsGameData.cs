namespace CodeGen;

public static partial class EmitterData
{
    private static void CsGameData(Writer w, List<TableInfo> tables)
    {
        CsDoc(w, 0, """
            데이터 테이블 모음(전역 하나, Shared/Schema/game-data.yml 의 표마다 속성 하나). 쓰는 곳은 GameData.Instance.Get<행 타입>(id) / GetAll<행 타입>() --
            읽기 전용 행(record struct 값), 없으면 null. 행 타입 하나 = 표 하나(공개 타입 spec 과 csv 행 둘 다), 없는 표는 던진다.
            Load: 표마다 Load(형식·범위·키 겹침 + OnLoaded) → ref 검사 → PostLoad(사람 코드, Net/GameData.cs) → Verify(클라이언트만, 표 밖과 맞춰 보기)
            → 전역에 둔다. 틀리면 "파일:줄 열" 과 함께 InvalidDataException 을 던지고 전역은 그대로다. Godot 을 모르는 코드라 StressBot·ClientTests 도 같이 쓴다.
            """);
        w.Line("public sealed partial class GameData");
        w.Line("{");
        w.Line(1, "private static GameData? s_instance;");
        w.Line();
        w.Line(1, "private readonly Dictionary<Type, object> _tables = [];");
        w.Line();
        w.Line(1, $"private GameData({string.Join(", ", tables.Select(t => $"{t.Def.Table} {t.Camel}"))})");
        w.Line(1, "{");
        foreach (var table in tables)
        {
            w.Line(2, $"{table.Def.Table} = {table.Camel};");
        }

        w.Line(1, "}");
        w.Line();
        w.Line(1, "/// <summary>Load 전에 부르면 던진다(null 을 돌려주지 않는다).</summary>");
        w.Line(1,
            "public static GameData Instance => s_instance ?? throw new InvalidOperationException(\"GameData.Load 전에 " +
            "Instance 를 불렀다\");");
        w.Line();
        w.Line(1, "public static bool IsLoaded => s_instance is not null;");
        foreach (var table in tables)
        {
            w.Line();
            w.Line(1, $"/// <summary>{EscapeXml(table.Def.Csv)}.</summary>");
            w.Line(1, $"public {table.Def.Table} {table.Def.Table} {{ get; }}");
        }

        CsGameDataLoad(w, tables);
        w.Line();
        w.Line(1, "public TRow? Get<TRow>(uint key)");
        w.Line(2, "where TRow : struct, IDataRow =>");
        w.Line(2, "Table<TRow>().TryGetValue(key, out var row) ? row : null;");
        w.Line();
        w.Line(1, "public IEnumerable<TRow> GetAll<TRow>()");
        w.Line(2, "where TRow : struct, IDataRow =>");
        w.Line(2, "Table<TRow>().Values;");
        w.Line();
        w.Line(1, "/// <summary>사람 코드(Net/GameData.cs): 표의 PostLoad 를 다른 표가 기대는 순서대로 부른다.</summary>");
        w.Line(1, "private partial void PostLoad();");
        w.Line();
        w.Line(1, "/// <summary>표 밖과 맞춰 보기(모델 파일 등). 클라이언트(Game/GameData.cs)만 구현하고, 봇·테스트에는 없다.</summary>");
        w.Line(1, "partial void Verify();");
        w.Line();
        CsGameDataCheckRefs(w, tables);
        w.Line();
        w.Line(1, "private IReadOnlyDictionary<uint, TRow> Table<TRow>()");
        w.Line(2, "where TRow : struct, IDataRow =>");
        w.Line(2, "_tables.TryGetValue(typeof(TRow), out var table)");
        w.Line(Indent3, "? (IReadOnlyDictionary<uint, TRow>)table");
        w.Line(Indent3, ": throw new InvalidOperationException($\"GameData 에 없는 표다: {typeof(TRow).Name}\");");
        w.Line("}");
    }

    private static void CsGameDataLoad(Writer w, List<TableInfo> tables)
    {
        w.Line();
        w.Line(1,
            $"/// <summary>dataDir 의 {string.Join("·", tables.Select(t => t.Def.Csv))} 를 읽어 전역에 둔다. 틀리면 던지고 전역은 " +
            $"그대로다.</summary>");
        w.Line(1,
            "public static void Load(string dataDir) => s_instance = Read(file => " +
            "CsvTable.Load(Path.Combine(dataDir, file)));");
        w.Line();
        w.Line(1, "/// <summary>전역에 두지 않고 읽기만 한다(테스트). open = csv 파일 이름 → 표.</summary>");
        w.Line(1, "public static GameData Read(Func<string, CsvTable> open)");
        w.Line(1, "{");
        w.Line(2,
            $"var data = new " +
            $"GameData({string.Join(", ", tables.Select(t => $"{t.Def.Table}.Load(open({CsString(t.Def.Csv)}))"))});");
        w.Line(2, "data.CheckRefs();");
        w.Line(2, "data.PostLoad();");
        w.Line(2, "data.Verify();");
        foreach (var table in tables)
        {
            var lang = Cs(table);
            w.Line(2, $"data._tables[typeof({CsPublic(table)})] = data.{table.Def.Table}.Rows;");
            if (lang.SpecType is not null)
            {
                w.Line(2, $"data._tables[typeof({lang.Row})] = data.{table.Def.Table}.RowsByKey;");
            }
        }

        w.Line(2, "return data;");
        w.Line(1, "}");
    }

    private static void CsGameDataCheckRefs(Writer w, List<TableInfo> tables)
    {
        w.Line(1, "// 열의 ref(다른 표의 키에 있어야 한다). PostLoad 전에 본다.");
        w.Line(1, "private void CheckRefs()");
        w.Line(1, "{");
        var hasAny = false;
        foreach (var table in tables)
        {
            var refs = table.Columns.Where(c => c.IsInCs && c.Ref is not null).ToList();
            if (refs.Count == 0)
            {
                continue;
            }

            if (hasAny)
            {
                w.Line();
            }

            hasAny = true;
            var source = table.Def.Table;
            var rowsExpr = Cs(table).SpecType is null ? $"{source}.All" : $"{source}.RowsByKey.Values.ToList()";
            w.Line(2, $"var {table.Camel}Rows = {rowsExpr};");
            w.Line(2, $"for (var index = 0; index < {table.Camel}Rows.Count; index++)");
            w.Line(2, "{");
            w.Line(Indent3, $"var row = {table.Camel}Rows[index];");
            foreach (var col in refs)
            {
                var target = col.Ref!;
                var message = $"throw new InvalidDataException($\"{{{source}.Where(index, {CsString(col.Name)})}} " +
                    $"{CsInterp(target.Def.Csv)} 에 없는 {CsInterp(target.RefNoun)} {{{{0}}}}\");";
                if (col.Kind == ColumnKind.List)
                {
                    w.Line(Indent3, $"foreach (var item in row.{col.CsField})");
                    w.Line(Indent3, "{");
                    w.Line(Indent4,
                        $"if ({target.Def.Table}.{(Cs(target).SpecType is null ? "Find" : "FindRow")}((uint)item) is " +
                        $"null)");
                    w.Line(Indent4, "{");
                    w.Line(Indent5, message.Replace("{{0}}", "{item}"));
                    w.Line(Indent4, "}");
                    w.Line(Indent3, "}");
                    continue;
                }

                var value = col.Def.IsOptional ? $"row.{col.CsField}.Value" : $"row.{col.CsField}";
                var conditions = new List<string>();
                if (col.Def.IsOptional)
                {
                    conditions.Add($"row.{col.CsField}.HasValue");
                }

                conditions.Add(
                    $"{target.Def.Table}.{(Cs(target).SpecType is null ? "Find" : "FindRow")}((uint){value}) is null");
                w.Line(Indent3, $"if ({string.Join(" && ", conditions)})");
                w.Line(Indent3, "{");
                w.Line(Indent4, message.Replace("{{0}}", "{" + CsFormatValue(col, value) + "}"));
                w.Line(Indent3, "}");
            }

            w.Line(2, "}");
        }

        w.Line(1, "}");
    }
}
