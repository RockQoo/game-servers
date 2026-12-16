namespace CodeGen;

/// <summary><see cref="List"/>의 항목(<see cref="ColumnInfo.Item"/>)은 정수 또는 id 다.</summary>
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

/// <summary>min·max 한쪽. 숫자 또는 Schema 상수(<see cref="Const"/>), <see cref="Value"/>는 검사용으로 생성기가 아는 값.</summary>
public sealed record Bound(double Value, string Text, ConstDef? Const);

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

    public bool IsInCpp { get; set; }
    public bool IsInCs { get; set; }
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
    public ColumnInfo? With { get; set; }
}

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
    public bool HasHook(TableLangDef? lang, string hook) => lang is not null && lang.Hooks.Contains(hook);
}

/// <summary>
/// 데이터 테이블(<c>tables:</c>) 모델과 검사. 오류는 파일:줄로 모은다.
/// 표는 yml 파일 하나에만 두고 그 파일에는 다른 항목(enums·consts·structs·packets)을 두지 않는다: 출력이 GameData 하나다.
/// </summary>
public sealed class DataModel
{
    public SchemaFile? File { get; internal set; }
    public List<TableInfo> Tables { get; } = [];

    /// <summary>C++ 이 include 할 Common/Gen 출력 이름(열거형·id·상수가 있는 yml).</summary>
    public SortedSet<string> CppOutputs { get; } = new(StringComparer.Ordinal);

    public static string Camel(string name)
    {
        var parts = name.Split(['_', '-'], StringSplitOptions.RemoveEmptyEntries);
        return parts.Length == 0 ? name
            : parts[0] + string.Concat(parts.Skip(1).Select(p => char.ToUpperInvariant(p[0]) + p[1..]));
    }

    public static string Pascal(string name)
    {
        var camel = Camel(name);
        return camel.Length == 0 ? camel : char.ToUpperInvariant(camel[0]) + camel[1..];
    }

    public static DataModel Build(IReadOnlyList<SchemaFile> files, WireModel wire,
                                  IReadOnlyDictionary<string, ConstDef> consts,
                                  IReadOnlyDictionary<string, Int64> intValues,
                                  IReadOnlyDictionary<string, string> constFiles,
                                  WireModel.Failer fail, WireModel.IdentChecker checkIdent,
                                  WireModel.DocChecker checkDoc) =>
        new DataModelBuilder(files, wire, consts, intValues, constFiles, fail, checkIdent, checkDoc).Build();
}
