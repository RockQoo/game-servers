using System.Text.RegularExpressions;

namespace CodeGen;

/// <summary>
/// <see cref="DataModel.Build"/>의 몸체. 받은 검사 콜백·상수 표는 생성자 인자로, 푸는 동안 쌓는 모델·이름 표는 필드로 든다.
/// 이 파일은 표·언어(cpp/cs)·참조·with, <c>DataModelBuilder.Columns.cs</c>는 열 타입·범위·값이다.
/// </summary>
internal sealed partial class DataModelBuilder(
    IReadOnlyList<SchemaFile> files, WireModel wire,
    IReadOnlyDictionary<string, ConstDef> consts,
    IReadOnlyDictionary<string, Int64> intValues,
    IReadOnlyDictionary<string, string> constFiles,
    WireModel.Failer fail, WireModel.IdentChecker checkIdent,
    WireModel.DocChecker checkDoc)
{
    private static readonly Regex s_typeName = new(@"^[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)*$");
    private static readonly Regex s_csTypeName = new(@"^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)?$");
    private static readonly string[] s_knownHooks = ["onLoaded", "postLoad"];
    // 목록 열 타입 "list<항목 타입>" 의 앞부분
    private const string ListPrefix = "list<";

    private readonly DataModel _model = new();
    private readonly Dictionary<string, string> _cppNames = new(StringComparer.Ordinal);
    private readonly Dictionary<string, string> _csNames = new(StringComparer.Ordinal);

    public DataModel Build()
    {
        var withTables = files.Where(f => f.Tables.Count > 0).ToList();
        if (withTables.Count == 0)
        {
            return _model;
        }

        if (withTables.Count > 1)
        {
            fail(string.Join(", ", withTables.Select(f => f.RelPath)), "표(tables)는 yml 파일 하나에만 둔다(출력 GameData 가 하나다)");
        }

        var file = withTables[0];
        _model.File = file;
        if (file.Enums.Count > 0 || file.Consts.Count > 0 || file.Ids.Count > 0 || file.AllStructs.Any()
            || file.CsClasses.Count > 0)
        {
            fail(file.RelPath, "표(tables)가 있는 yml 에는 다른 항목(enums·consts·ids·structs·packets·csClasses)을 두지 않는다");
        }

        _cppNames["GameData"] = file.RelPath;
        _csNames["GameData"] = file.RelPath;
        AddTables(file);
        CheckTestDefaults();
        ResolveRefsAndWith();
        return _model;
    }

    private void AddTables(SchemaFile file)
    {
        var tableNames = new Dictionary<string, string>(StringComparer.Ordinal);
        var csvNames = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var def in file.Tables)
        {
            var table = new TableInfo(def);
            if (!tableNames.TryAdd(def.Name, def.Where))
            {
                fail(def.Where, $"표 이름 '{def.Name}' 이 겹친다(처음: {tableNames[def.Name]})");
                continue;
            }

            CheckTable(def, csvNames);
            AddColumns(def, table);
            ResolveKey(def, table);
            _model.Tables.Add(table);
        }
    }

    private void CheckTable(TableDef def, Dictionary<string, string> csvNames)
    {
        checkIdent(def.Name, def.Where, "표 이름", false, false);
        checkIdent(def.Table, def.Where, "표 클래스", true, true);
        checkDoc(def.Doc, def.Where, $"표 {def.Name}");
        if (!csvNames.TryAdd(def.Csv, def.Where))
        {
            fail(def.Where, $"{def.Name}: csv '{def.Csv}' 를 다른 표도 읽는다({csvNames[def.Csv]})");
        }

        if (!Regex.IsMatch(def.Csv, @"^[A-Za-z0-9_\-]+\.csv$"))
        {
            fail(def.Where, $"{def.Name}: csv 는 Shared/Data/ 안 파일 이름(이름.csv)이다({def.Csv})");
        }

        if (def.Cpp is null && def.Cs is null)
        {
            fail(def.Where, $"{def.Name}: cpp·cs 둘 다 false 면 만들 곳이 없다");
        }

        CheckLang(def, def.Cpp, isCpp: true);
        CheckLang(def, def.Cs, isCpp: false);
        if (def.TestDefault is { } test)
        {
            checkIdent("k" + test.Name, test.Where, "testDefault 상수", true, false);
            checkDoc(test.Doc, test.Where, $"{def.Name} testDefault");
            if (def.Cpp is null)
            {
                fail(test.Where, $"{def.Name}: testDefault 는 C++ LoadFromText 용인데 cpp 가 false 다");
            }
        }
    }

    private void AddColumns(TableDef def, TableInfo table)
    {
        var columnNames = new Dictionary<string, string>(StringComparer.Ordinal);
        var cppFields = new Dictionary<string, string>(StringComparer.Ordinal);
        var csFields = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var col in def.Columns)
        {
            if (!columnNames.TryAdd(col.Name, col.Where))
            {
                fail(col.Where, $"{def.Name}: 열 이름 '{col.Name}' 이 겹친다(처음: {columnNames[col.Name]})");
                continue;
            }

            var info = ResolveColumn(def, col);
            table.Columns.Add(info);
            if (info.IsInCpp && !cppFields.TryAdd(info.CppField, col.Where))
            {
                fail(col.Where, $"{def.Name}: C++ 필드 이름 '{info.CppField}' 이 겹친다(처음: {cppFields[info.CppField]})");
            }

            if (info.IsInCs && !csFields.TryAdd(info.CsField, col.Where))
            {
                fail(col.Where, $"{def.Name}: C# 필드 이름 '{info.CsField}' 이 겹친다(처음: {csFields[info.CsField]})");
            }
        }
    }

    private void ResolveKey(TableDef def, TableInfo table)
    {
        if (def.Key is { } keyName)
        {
            table.Key = table.Columns.FirstOrDefault(c => c.Name == keyName);
            if (table.Key is null)
            {
                fail(def.Where, $"{def.Name}: 키 열 '{keyName}' 이 columns 에 없다");
            }
            else if (table.Key.Kind is not (ColumnKind.Int or ColumnKind.Id)
                && !(table.Key.Kind == ColumnKind.Enum && table.Key.Names == EnumNames.Number))
            {
                fail(table.Key.Def.Where,
                    $"{def.Name}: 키 열 '{keyName}' 은 정수·id·숫자 열거형이어야 한다({table.Key.Def.TypeText})");
            }
            else if (table.Key.Def.IsOptional || table.Key.Def.Default is not null
                     || table.Key.Def.Empty is not null)
            {
                fail(table.Key.Def.Where, $"{def.Name}: 키 열 '{keyName}' 은 늘 있어야 한다(optional·default·empty 금지)");
            }
            else if (def.Cpp is not null && !table.Key.IsInCpp || def.Cs is not null && !table.Key.IsInCs)
            {
                fail(table.Key.Def.Where, $"{def.Name}: 키 열 '{keyName}' 은 표를 만드는 언어 모두에서 읽어야 한다");
            }

            if (def.KeyDup is { } dup && dup.Split("{}").Length != 2)
            {
                fail(def.Where, $"{def.Name}: keyDup 에는 {{}} 가 하나 있어야 한다({dup})");
            }
        }
        else
        {
            if (def.Cs is not null)
            {
                fail(def.Where, $"{def.Name}: C# 표는 key 가 있어야 한다(GameData.Get<T>(uint) 로 찾는다)");
            }

            if (def.KeyDup is not null || def.RefNoun is not null)
            {
                fail(def.Where, $"{def.Name}: key 가 없는 표에 keyDup·refNoun 을 적었다");
            }
        }
    }

    private void CheckTestDefaults()
    {
        // 테스트 기본 csv 는 LoadFromText 의 뒤쪽 기본 인자다 -- 하나가 있으면 그 뒤 C++ 표도 모두 있어야 한다.
        var cppTables = _model.Tables.Where(t => t.Def.Cpp is not null).ToList();
        for (var i = 0; i + 1 < cppTables.Count; i++)
        {
            if (cppTables[i].Def.TestDefault is { } test && cppTables[i + 1].Def.TestDefault is null)
            {
                fail(test.Where,
                    $"{cppTables[i].Name}: testDefault 는 뒤의 C++ 표({cppTables[i + 1].Name})에도 있어야 한다(기본 인자는 뒤에서부터)");
            }
        }
    }

    private void ResolveRefsAndWith()
    {
        // 참조와 with 짝: 표를 다 읽은 뒤에 푼다(뒤에 나온 표도 가리킨다).
        foreach (var table in _model.Tables)
        {
            foreach (var col in table.Columns)
            {
                ResolveRef(table, col);
                ResolveWith(table, col);
            }
        }
    }

    private void Claim(Dictionary<string, string> names, string name, string where, string lang)
    {
        if (!names.TryAdd(name, where))
        {
            fail(where, $"{lang} 이름 '{name}' 이 겹친다(처음: {names[name]})");
        }
    }

    private void CheckLang(TableDef def, TableLangDef? lang, bool isCpp)
    {
        if (lang is null)
        {
            return;
        }

        var langName = isCpp ? "C++" : "C#";
        if (isCpp)
        {
            checkIdent(lang.Row, lang.Where, "C++ 행 구조체", true, false);
            Claim(_cppNames, lang.Row, lang.Where, langName);
            Claim(_cppNames, def.Table, lang.Where, langName);
            if (lang.SpecType is { } spec && !s_typeName.IsMatch(spec))
            {
                fail(lang.Where, $"{def.Name}: spec.type '{spec}' 은 C++ 타입 이름이 아니다");
            }

            if (lang.SpecType is not null && lang.SpecKey is null)
            {
                fail(lang.Where, $"{def.Name}: C++ spec 은 {{type, key}} 다(key = 그 타입의 키 필드)");
            }

            if (lang.SpecKey is { } specKey)
            {
                checkIdent(specKey, lang.Where, "C++ spec 키 필드", true, false);
            }

            if (lang.SpecType is null && def.Key is null)
            {
                fail(lang.Where, $"{def.Name}: key 가 없는 표는 spec(공개 타입)이 있어야 한다(Get 으로 찾을 것이 없다)");
            }
        }
        else
        {
            if (!s_csTypeName.IsMatch(lang.Row))
            {
                fail(lang.Where, $"{def.Name}: C# row '{lang.Row}' 은 타입 이름(또는 Outer.Inner)이 아니다");
            }

            foreach (var part in lang.Row.Split('.'))
            {
                checkIdent(part, lang.Where, "C# 행 타입", false, true);
            }

            Claim(_csNames, lang.Row, lang.Where, langName);
            Claim(_csNames, def.Table, lang.Where, langName);
            if (lang.SpecKey is not null)
            {
                fail(lang.Where, $"{def.Name}: C# spec 은 타입 이름 하나다(키는 IDataRow.Key)");
            }

            if (lang.SpecType is { } spec)
            {
                checkIdent(spec, lang.Where, "C# spec 타입", false, true);
            }

            if (lang.Hooks.Contains("postLoad"))
            {
                fail(lang.Where,
                    $"{def.Name}: C# 은 postLoad 를 선언하지 않는다(사람 partial 이 원하는 모양으로 두고 GameData.PostLoad 가 부른다)");
            }
        }

        if (lang.SpecType is not null)
        {
            Claim(isCpp ? _cppNames : _csNames, lang.SpecType, lang.Where, langName);
        }

        foreach (var hook in lang.Hooks)
        {
            if (!s_knownHooks.Contains(hook))
            {
                fail(lang.Where, $"{def.Name}: 모르는 hook '{hook}'(쓸 수 있는 것: {string.Join(", ", s_knownHooks)})");
            }
        }

        if (lang.Hooks.Count != lang.Hooks.Distinct().Count())
        {
            fail(lang.Where, $"{def.Name}: hooks 에 같은 것이 두 번 있다");
        }
    }

    private void ResolveRef(TableInfo table, ColumnInfo col)
    {
        if (col.Def.Ref is not { } refName)
        {
            return;
        }

        var label = $"{table.Name}.{col.Name}";
        var target = _model.Tables.FirstOrDefault(t => t.Name == refName);
        if (target is null)
        {
            fail(col.Def.Where, $"{label}: ref 대상 표 '{refName}' 이 없다");
            return;
        }

        if (target.Key is null)
        {
            fail(col.Def.Where, $"{label}: ref 대상 표 '{refName}' 에 key 가 없다");
            return;
        }

        var mineType = col.Item is null ? col.Def.TypeText : col.Def.TypeText[ListPrefix.Length..^1];
        if (mineType != target.Key.Def.TypeText)
        {
            fail(col.Def.Where,
                $"{label}: ref 열 타입 {mineType} 이 {refName}.{target.Key.Name} 의 타입 {target.Key.Def.TypeText} 와 다르다");
            return;
        }

        if (col.IsInCpp && !target.Key.IsInCpp || col.IsInCs && !target.Key.IsInCs)
        {
            fail(col.Def.Where, $"{label}: ref 대상 표 '{refName}' 가 이 열을 읽는 언어에 없다");
            return;
        }

        col.Ref = target;
    }

    private void ResolveWith(TableInfo table, ColumnInfo col)
    {
        if (col.Def.With is not { } partnerName)
        {
            return;
        }

        var label = $"{table.Name}.{col.Name}";
        var partner = table.Columns.FirstOrDefault(c => c.Name == partnerName);
        if (partner is null || partner == col)
        {
            fail(col.Def.Where, $"{label}: with 짝 '{partnerName}' 이 이 표에 없다");
            return;
        }

        if (partner.Def.With is { } back && back != col.Name)
        {
            fail(col.Def.Where, $"{label}: with 짝 '{partnerName}' 은 다른 열({back})과 짝이다");
            return;
        }

        if (partner.IsInCpp != col.IsInCpp || partner.IsInCs != col.IsInCs)
        {
            fail(col.Def.Where, $"{label}: with 짝 '{partnerName}' 과 읽는 언어가 다르다");
            return;
        }

        col.With = partner;
    }
}
