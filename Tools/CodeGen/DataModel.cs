using System.Globalization;
using System.Text.RegularExpressions;

namespace CodeGen;

/// <summary>열 값의 종류. <see cref="List"/>는 항목(<see cref="ColumnInfo.Item"/>)이 정수 또는 id 다.</summary>
public enum ColumnKind
{
    Int,
    Float,
    String,
    Id,
    Enum,
    List,
}

/// <summary>열거형 열의 csv 글자: snake(ReflectKill → reflect_kill), exact(값 이름 그대로), number(숫자, 값 목록 안).</summary>
public enum EnumNames
{
    Snake,
    Exact,
    Number,
}

/// <summary>범위 한쪽(min·max). 숫자 그대로 또는 Schema 상수(<see cref="Const"/>)이고 <see cref="Value"/>는 생성기가 아는 값(검사용).</summary>
public sealed record Bound(double Value, string Text, ConstDef? Const);

/// <summary>푼 열 하나.</summary>
public sealed class ColumnInfo(ColumnDef def)
{
    public ColumnDef Def { get; } = def;
    public string Name => Def.Name;
    public ColumnKind Kind { get; set; }

    /// <summary>정수 밑 타입(Int·Id·숫자 열거형·List 항목).</summary>
    public TypeInfo? Prim { get; set; }

    public IdDef? Id { get; set; }
    public EnumDef? Enum { get; set; }
    public EnumNames Names { get; set; }

    /// <summary>List 의 항목(Int 또는 Id).</summary>
    public ColumnInfo? Item { get; set; }

    public bool InCpp { get; set; }
    public bool InCs { get; set; }
    public string CppField { get; set; } = "";
    public string CsField { get; set; } = "";
    public Bound? Min { get; set; }
    public Bound? Max { get; set; }
    public Bound? MinCount { get; set; }
    public Bound? MaxCount { get; set; }
    public string Label => Def.Label ?? Def.Name;

    /// <summary>default·empty 를 푼 값(열거형은 값 이름, 정수·float 은 숫자 글자, 문자열은 그대로).</summary>
    public string? Default { get; set; }

    public string? Empty { get; set; }
    public TableInfo? Ref { get; set; }
    public long? None { get; set; }
    public ColumnInfo? With { get; set; }
}

/// <summary>푼 표 하나.</summary>
public sealed class TableInfo(TableDef def)
{
    public TableDef Def { get; } = def;
    public string Name => Def.Name;
    public List<ColumnInfo> Columns { get; } = [];
    public ColumnInfo? Key { get; set; }

    /// <summary>표 이름의 camel(LoadFromText 매개변수 zonesCsv 같은 것).</summary>
    public string Camel => DataModel.Camel(Def.Name);

    public string KeyDup => Def.KeyDup ?? $"{Def.Key} {{}} 가 겹친다";
    public string RefNoun => Def.RefNoun ?? "id";
    public bool Hook(TableLangDef? lang, string hook) => lang is not null && lang.Hooks.Contains(hook);
}

/// <summary>
/// 데이터 테이블(3단계, <c>tables:</c>) 모델과 검사. 열 타입(정수·float·문자열·id·열거형·list), 범위(숫자 또는 상수), 선택 열(default·empty·optional·with),
/// 키·키 겹침, 다른 표 참조(ref)를 풀고, 실제로 깨지는 것(이름 중복, 모르는 타입·열거자·상수, 키·참조 대상 없음, 범위가 타입 밖)을 파일:줄로 모은다.
/// 표는 yml 파일 하나에만 두고, 그 파일에는 다른 항목(enums·consts·structs·packets)을 두지 않는다(출력 GameData 하나).
/// </summary>
public sealed class DataModel
{
    public SchemaFile? File { get; private set; }
    public List<TableInfo> Tables { get; } = [];

    /// <summary>C++ 이 include 할 Common/Gen 출력 이름(열거형·id·상수가 있는 yml).</summary>
    public SortedSet<string> CppOutputs { get; } = new(StringComparer.Ordinal);

    private static readonly Regex TypeName = new(@"^[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)*$");
    private static readonly Regex CsTypeName = new(@"^[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)?$");
    private static readonly string[] KnownHooks = ["onLoaded", "postLoad"];

    public static string Camel(string name)
    {
        var parts = name.Split(['_', '-'], StringSplitOptions.RemoveEmptyEntries);
        return parts.Length == 0 ? name : parts[0] + string.Concat(parts.Skip(1).Select(p => char.ToUpperInvariant(p[0]) + p[1..]));
    }

    public static string Pascal(string name)
    {
        var camel = Camel(name);
        return camel.Length == 0 ? camel : char.ToUpperInvariant(camel[0]) + camel[1..];
    }

    public static DataModel Build(IReadOnlyList<SchemaFile> files, WireModel wire, IReadOnlyDictionary<string, ConstDef> consts,
                                  IReadOnlyDictionary<string, long> intValues, IReadOnlyDictionary<string, string> constFiles,
                                  WireModel.Failer fail, WireModel.IdentChecker checkIdent, WireModel.DocChecker checkDoc)
    {
        var model = new DataModel();
        var withTables = files.Where(f => f.Tables.Count > 0).ToList();
        if (withTables.Count == 0)
        {
            return model;
        }

        if (withTables.Count > 1)
        {
            fail(string.Join(", ", withTables.Select(f => f.RelPath)), "표(tables)는 yml 파일 하나에만 둔다(출력 GameData 가 하나다)");
        }

        var file = withTables[0];
        model.File = file;
        if (file.Enums.Count > 0 || file.Consts.Count > 0 || file.Ids.Count > 0 || file.AllStructs.Any() || file.CsClasses.Count > 0)
        {
            fail(file.RelPath, "표(tables)가 있는 yml 에는 다른 항목(enums·consts·ids·structs·packets·csClasses)을 두지 않는다");
        }

        var tableNames = new Dictionary<string, string>(StringComparer.Ordinal);
        var cppNames = new Dictionary<string, string>(StringComparer.Ordinal) { ["GameData"] = file.RelPath };
        var csNames = new Dictionary<string, string>(StringComparer.Ordinal) { ["GameData"] = file.RelPath };
        var csvNames = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var def in file.Tables)
        {
            var table = new TableInfo(def);
            if (!tableNames.TryAdd(def.Name, def.Where))
            {
                fail(def.Where, $"표 이름 '{def.Name}' 이 겹친다(처음: {tableNames[def.Name]})");
                continue;
            }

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

            CheckLang(def, def.Cpp, cpp: true);
            CheckLang(def, def.Cs, cpp: false);
            if (def.TestDefault is { } test)
            {
                checkIdent("k" + test.Name, test.Where, "testDefault 상수", true, false);
                checkDoc(test.Doc, test.Where, $"{def.Name} testDefault");
                if (def.Cpp is null)
                {
                    fail(test.Where, $"{def.Name}: testDefault 는 C++ LoadFromText 용인데 cpp 가 false 다");
                }
            }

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
                if (info.InCpp && !cppFields.TryAdd(info.CppField, col.Where))
                {
                    fail(col.Where, $"{def.Name}: C++ 필드 이름 '{info.CppField}' 이 겹친다(처음: {cppFields[info.CppField]})");
                }

                if (info.InCs && !csFields.TryAdd(info.CsField, col.Where))
                {
                    fail(col.Where, $"{def.Name}: C# 필드 이름 '{info.CsField}' 이 겹친다(처음: {csFields[info.CsField]})");
                }
            }

            if (def.Key is { } keyName)
            {
                table.Key = table.Columns.FirstOrDefault(c => c.Name == keyName);
                if (table.Key is null)
                {
                    fail(def.Where, $"{def.Name}: 키 열 '{keyName}' 이 columns 에 없다");
                }
                else if (table.Key.Kind is not (ColumnKind.Int or ColumnKind.Id) && !(table.Key.Kind == ColumnKind.Enum && table.Key.Names == EnumNames.Number))
                {
                    fail(table.Key.Def.Where, $"{def.Name}: 키 열 '{keyName}' 은 정수·id·숫자 열거형이어야 한다({table.Key.Def.TypeText})");
                }
                else if (table.Key.Def.Optional || table.Key.Def.Default is not null || table.Key.Def.Empty is not null)
                {
                    fail(table.Key.Def.Where, $"{def.Name}: 키 열 '{keyName}' 은 늘 있어야 한다(optional·default·empty 금지)");
                }
                else if (def.Cpp is not null && !table.Key.InCpp || def.Cs is not null && !table.Key.InCs)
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

            model.Tables.Add(table);
        }

        // 테스트 기본 csv 는 LoadFromText 의 뒤쪽 기본 인자다 -- 하나가 있으면 그 뒤 C++ 표도 모두 있어야 한다.
        var cppTables = model.Tables.Where(t => t.Def.Cpp is not null).ToList();
        for (var i = 0; i + 1 < cppTables.Count; i++)
        {
            if (cppTables[i].Def.TestDefault is { } test && cppTables[i + 1].Def.TestDefault is null)
            {
                fail(test.Where, $"{cppTables[i].Name}: testDefault 는 뒤의 C++ 표({cppTables[i + 1].Name})에도 있어야 한다(기본 인자는 뒤에서부터)");
            }
        }

        // 참조와 with 짝: 표를 다 읽은 뒤에 푼다(뒤에 나온 표도 가리킨다).
        foreach (var table in model.Tables)
        {
            foreach (var col in table.Columns)
            {
                ResolveRef(table, col);
                ResolveWith(table, col);
            }
        }

        return model;

        void Claim(Dictionary<string, string> names, string name, string where, string lang)
        {
            if (!names.TryAdd(name, where))
            {
                fail(where, $"{lang} 이름 '{name}' 이 겹친다(처음: {names[name]})");
            }
        }

        void CheckLang(TableDef def, TableLangDef? lang, bool cpp)
        {
            if (lang is null)
            {
                return;
            }

            var langName = cpp ? "C++" : "C#";
            if (cpp)
            {
                checkIdent(lang.Row, lang.Where, "C++ 행 구조체", true, false);
                Claim(cppNames, lang.Row, lang.Where, langName);
                Claim(cppNames, def.Table, lang.Where, langName);
                if (lang.SpecType is { } spec && !TypeName.IsMatch(spec))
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
                if (!CsTypeName.IsMatch(lang.Row))
                {
                    fail(lang.Where, $"{def.Name}: C# row '{lang.Row}' 은 타입 이름(또는 Outer.Inner)이 아니다");
                }

                foreach (var part in lang.Row.Split('.'))
                {
                    checkIdent(part, lang.Where, "C# 행 타입", false, true);
                }

                Claim(csNames, lang.Row, lang.Where, langName);
                Claim(csNames, def.Table, lang.Where, langName);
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
                    fail(lang.Where, $"{def.Name}: C# 은 postLoad 를 선언하지 않는다(사람 partial 이 원하는 모양으로 두고 GameData.PostLoad 가 부른다)");
                }
            }

            if (lang.SpecType is not null)
            {
                Claim(cpp ? cppNames : csNames, lang.SpecType, lang.Where, langName);
            }

            foreach (var hook in lang.Hooks)
            {
                if (!KnownHooks.Contains(hook))
                {
                    fail(lang.Where, $"{def.Name}: 모르는 hook '{hook}'(쓸 수 있는 것: {string.Join(", ", KnownHooks)})");
                }
            }

            if (lang.Hooks.Count != lang.Hooks.Distinct().Count())
            {
                fail(lang.Where, $"{def.Name}: hooks 에 같은 것이 두 번 있다");
            }
        }

        ColumnInfo ResolveColumn(TableDef table, ColumnDef col)
        {
            var info = new ColumnInfo(col)
            {
                InCpp = table.Cpp is not null && col.CppOn,
                InCs = table.Cs is not null && col.CsOn,
            };
            info.CppField = col.Cpp ?? Camel(col.Name);
            info.CsField = col.Cs ?? Pascal(col.Name);
            var label = $"{table.Name}.{col.Name}";
            checkIdent(col.Name, col.Where, "열 이름", false, false);
            checkDoc(col.Doc, col.Where, label);
            if (info.InCpp)
            {
                checkIdent(info.CppField, col.Where, "C++ 필드", true, false);
            }

            if (info.InCs)
            {
                checkIdent(info.CsField, col.Where, "C# 필드", false, true);
            }

            if (!col.CppOn && !col.CsOn && (col.Ref is not null || table.Key == col.Name))
            {
                fail(col.Where, $"{label}: 어느 쪽도 읽지 않는 열에 key·ref 를 걸었다");
            }

            ResolveType(info, col.TypeText, col.TypeWhere, label, allowList: true);
            if (info.Kind == ColumnKind.List)
            {
                if (info.Item is { } item)
                {
                    item.Min = ResolveBound(col.Min, item, label, "min", required: true);
                    item.Max = ResolveBound(col.Max, item, label, "max", required: true);
                    CheckOrder(item.Min, item.Max, col.Where, label);
                }

                var count = new ColumnInfo(col) { Kind = ColumnKind.Int, Prim = TypeInfo.All["int32"], InCpp = info.InCpp, InCs = info.InCs };
                info.MinCount = ResolveBound(col.MinCount, count, label, "minCount", required: true);
                info.MaxCount = ResolveBound(col.MaxCount, count, label, "maxCount", required: true);
                CheckOrder(info.MinCount, info.MaxCount, col.Where, label);
                if (info.MinCount is { Value: < 0 })
                {
                    fail(col.Where, $"{label}: minCount 는 0 이상이다");
                }

                if (col.Default is not null || col.Empty is not null || col.Optional)
                {
                    fail(col.Where, $"{label}: list 는 default·empty·optional 을 쓰지 않는다(빈 칸 = 개수 0 → minCount 로 막는다)");
                }
            }
            else
            {
                if (col.MinCount is not null || col.MaxCount is not null || col.Unique)
                {
                    fail(col.Where, $"{label}: minCount·maxCount·unique 는 list 열만 쓴다");
                }

                var ranged = info.Kind is ColumnKind.Int or ColumnKind.Float or ColumnKind.Id
                             || info.Kind == ColumnKind.Enum && info.Names == EnumNames.Number;
                if (ranged)
                {
                    info.Min = ResolveBound(col.Min, info, label, "min", required: true);
                    info.Max = ResolveBound(col.Max, info, label, "max", required: true);
                    CheckOrder(info.Min, info.Max, col.Where, label);
                }
                else if (col.Min is not null || col.Max is not null)
                {
                    fail(col.Where, $"{label}: min·max 는 정수·float·id·숫자 열거형 열만 쓴다");
                }
            }

            if (col.Names is not null && info.Kind != ColumnKind.Enum)
            {
                fail(col.Where, $"{label}: names 는 열거형 열만 쓴다");
            }

            if (col.Optional && (col.Default is not null || col.Empty is not null))
            {
                fail(col.Where, $"{label}: optional 이면 default·empty 를 같이 쓰지 않는다(없으면 값 없음)");
            }

            if (col.With is not null && !col.Optional)
            {
                fail(col.Where, $"{label}: with 는 optional 열끼리 쓴다");
            }

            info.Default = col.Default is { } d ? ResolveValue(info, d, col.Where, label, "default") : null;
            info.Empty = col.Empty is { } e ? ResolveValue(info, e, col.Where, label, "empty") : null;
            if (col.None is not null && col.Ref is null)
            {
                fail(col.Where, $"{label}: none 은 ref 열만 쓴다");
            }

            if (info.InCpp)
            {
                AddOutputs(info);
            }

            return info;
        }

        void ResolveType(ColumnInfo info, string typeText, string where, string label, bool allowList)
        {
            if (allowList && typeText.StartsWith("list<", StringComparison.Ordinal) && typeText.EndsWith('>'))
            {
                info.Kind = ColumnKind.List;
                var item = new ColumnInfo(info.Def) { InCpp = info.InCpp, InCs = info.InCs };
                ResolveType(item, typeText[5..^1], where, label, allowList: false);
                if (item.Kind is not (ColumnKind.Int or ColumnKind.Id))
                {
                    fail(where, $"{label}: list 항목은 정수 또는 id 다({typeText})");
                }

                info.Item = item;
                return;
            }

            switch (typeText)
            {
                case "float":
                    info.Kind = ColumnKind.Float;
                    return;
                case "string":
                    info.Kind = ColumnKind.String;
                    return;
            }

            if (TypeInfo.All.TryGetValue(typeText, out var prim) && prim.IsInteger && !prim.IsSize)
            {
                info.Kind = ColumnKind.Int;
                info.Prim = prim;
                return;
            }

            if (wire.Ids.TryGetValue(typeText, out var id))
            {
                info.Kind = ColumnKind.Id;
                info.Id = id.Def;
                info.Prim = id.Def.Type;
                return;
            }

            if (wire.Enums.TryGetValue(typeText, out var e))
            {
                info.Kind = ColumnKind.Enum;
                info.Enum = e.Def;
                info.Prim = e.Def.Type;
                info.Names = info.Def.Names switch
                {
                    null or "snake" => EnumNames.Snake,
                    "exact" => EnumNames.Exact,
                    "number" => EnumNames.Number,
                    var other => Bad(EnumNames.Snake, $"names 는 snake·exact·number 다({other})"),
                };
                if (info.InCs && e.Def.CsName is null)
                {
                    fail(where, $"{label}: 열거형 {typeText} 는 C# 에 없다(cs: false) -- 이 열을 C# 이 읽으면 열거형에 cs 이름을 준다");
                }

                if (e.Def.CsConsts && info.InCs)
                {
                    fail(where, $"{label}: 열거형 {typeText} 는 C# 에서 상수 클래스(csConsts)라 열 타입으로 못 쓴다");
                }

                return;
            }

            fail(where, $"{label}: 모르는 타입 '{typeText}'(int8~int64·uint8~uint32·float·string·ids.yml 의 id·열거형·list<정수|id>)");
            info.Kind = ColumnKind.String;

            T Bad<T>(T fallback, string message)
            {
                fail(where, $"{label}: {message}");
                return fallback;
            }
        }

        Bound? ResolveBound((string Text, string Where)? located, ColumnInfo info, string label, string what, bool required)
        {
            if (located is not { } loc)
            {
                if (required)
                {
                    fail(info.Def.Where, $"{label}: {what} 가 없다(범위는 늘 적는다)");
                }

                return null;
            }

            var isFloat = info.Kind == ColumnKind.Float;
            if (double.TryParse(loc.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out var number))
            {
                if (!isFloat && (number != Math.Floor(number) || loc.Text.Contains('.') || loc.Text.Contains('e') || loc.Text.Contains('E')))
                {
                    fail(loc.Where, $"{label}: {what} {loc.Text} 이 정수가 아니다");
                    return null;
                }

                return CheckFits(new Bound(number, loc.Text, null), info, label, what, loc.Where);
            }

            if (!consts.TryGetValue(loc.Text, out var def))
            {
                fail(loc.Where, $"{label}: {what} '{loc.Text}' 은 숫자도 Schema 상수도 아니다");
                return null;
            }

            if (info.InCpp && !def.Cpp || info.InCs && !def.Cs)
            {
                fail(loc.Where, $"{label}: {what} 상수 {loc.Text} 가 이 열을 읽는 언어에 없다");
                return null;
            }

            if (def.Type.IsInteger)
            {
                if (isFloat)
                {
                    fail(loc.Where, $"{label}: float 열의 {what} 에 정수 상수 {loc.Text} 를 썼다(float 상수를 쓴다)");
                    return null;
                }

                return intValues.TryGetValue(def.Name, out var value) ? CheckFits(new Bound(value, loc.Text, def), info, label, what, loc.Where) : null;
            }

            if (!isFloat)
            {
                fail(loc.Where, $"{label}: 정수 열의 {what} 에 float 상수 {loc.Text} 를 썼다");
                return null;
            }

            if (def.Literal is null)
            {
                fail(loc.Where, $"{label}: {what} 상수 {loc.Text} 는 식(expr)이라 범위에 못 쓴다(값을 적은 상수만)");
                return null;
            }

            var floatValue = double.Parse(def.Literal, NumberStyles.Float, CultureInfo.InvariantCulture);
            return new Bound(floatValue, loc.Text, def);
        }

        Bound? CheckFits(Bound bound, ColumnInfo info, string label, string what, string where)
        {
            if (info.Kind == ColumnKind.Float)
            {
                return bound;
            }

            var prim = info.Prim ?? TypeInfo.All["int64"];
            if (bound.Value < prim.Min || bound.Value > prim.Max)
            {
                fail(where, $"{label}: {what} {bound.Text} 이 {prim.Name} 범위({prim.Min} ~ {prim.Max}) 밖이다");
                return null;
            }

            // 읽는 함수(C++ CsvFile::Row::Int 는 int64, C# CsvTable.Row.Int 는 int)가 받는 범위.
            if (info.InCs && (bound.Value < int.MinValue || bound.Value > int.MaxValue))
            {
                fail(where, $"{label}: {what} {bound.Text} 이 C# 읽기(int) 범위 밖이다");
                return null;
            }

            return bound;
        }

        void CheckOrder(Bound? min, Bound? max, string where, string label)
        {
            if (min is not null && max is not null && min.Value > max.Value)
            {
                fail(where, $"{label}: min({min.Text}) 이 max({max.Text}) 보다 크다");
            }
        }

        // default·empty 값. 열거형은 값 이름, 정수·id 는 범위 안 정수, float 은 숫자, 문자열은 그대로.
        string? ResolveValue(ColumnInfo info, string text, string where, string label, string what)
        {
            switch (info.Kind)
            {
                case ColumnKind.String:
                    if (text.Contains('"') || text.Contains('\\'))
                    {
                        fail(where, $"{label}: {what} 문자열에 \" 나 \\ 를 쓰지 않는다");
                    }

                    return text;
                case ColumnKind.Float:
                    if (!double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var f))
                    {
                        fail(where, $"{label}: {what} '{text}' 이 숫자가 아니다");
                        return null;
                    }

                    if (info.Min is { } fmin && f < fmin.Value || info.Max is { } fmax && f > fmax.Value)
                    {
                        fail(where, $"{label}: {what} {text} 이 범위 밖이다");
                    }

                    return text;
                case ColumnKind.Int or ColumnKind.Id:
                    if (!long.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var n))
                    {
                        fail(where, $"{label}: {what} '{text}' 이 정수가 아니다");
                        return null;
                    }

                    if (info.Min is { } min && n < min.Value || info.Max is { } max && n > max.Value)
                    {
                        fail(where, $"{label}: {what} {text} 이 범위 밖이다");
                    }

                    return text;
                case ColumnKind.Enum:
                    if (info.Enum!.Values.FirstOrDefault(v => v.Name == text) is not { } value)
                    {
                        fail(where, $"{label}: {what} '{text}' 은 {info.Enum.Name} 의 열거자가 아니다");
                        return null;
                    }

                    if (info.InCs && !value.Cs)
                    {
                        fail(where, $"{label}: {what} {text} 가 C# 열거형에 없다");
                    }

                    return text;
                default:
                    return null;
            }
        }

        void AddOutputs(ColumnInfo info)
        {
            if (info.Item is { } item)
            {
                AddOutputs(item);
            }

            if (info.Id is { } id)
            {
                model.CppOutputs.Add(wire.Ids[id.Name].Output);
            }

            if (info.Enum is { } e)
            {
                model.CppOutputs.Add(wire.Enums[e.Name].Output);
            }

            foreach (var bound in new[] { info.Min, info.Max, info.MinCount, info.MaxCount, info.Item?.Min, info.Item?.Max })
            {
                if (bound?.Const is { } c && constFiles.TryGetValue(c.Name, out var output))
                {
                    model.CppOutputs.Add(output);
                }
            }
        }

        void ResolveRef(TableInfo table, ColumnInfo col)
        {
            if (col.Def.Ref is not { } refName)
            {
                return;
            }

            var label = $"{table.Name}.{col.Name}";
            var target = model.Tables.FirstOrDefault(t => t.Name == refName);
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

            var mineType = col.Item is null ? col.Def.TypeText : col.Def.TypeText[5..^1];
            if (mineType != target.Key.Def.TypeText)
            {
                fail(col.Def.Where, $"{label}: ref 열 타입 {mineType} 이 {refName}.{target.Key.Name} 의 타입 {target.Key.Def.TypeText} 와 다르다");
                return;
            }

            if (col.InCpp && !target.Key.InCpp || col.InCs && !target.Key.InCs)
            {
                fail(col.Def.Where, $"{label}: ref 대상 표 '{refName}' 가 이 열을 읽는 언어에 없다");
                return;
            }

            if (col.Def.None is { } none)
            {
                if (!long.TryParse(none, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var noneValue))
                {
                    fail(col.Def.Where, $"{label}: none '{none}' 이 정수가 아니다");
                    return;
                }

                col.None = noneValue;
            }

            col.Ref = target;
        }

        void ResolveWith(TableInfo table, ColumnInfo col)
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

            if (partner.InCpp != col.InCpp || partner.InCs != col.InCs)
            {
                fail(col.Def.Where, $"{label}: with 짝 '{partnerName}' 과 읽는 언어가 다르다");
                return;
            }

            col.With = partner;
        }
    }
}
