using System.Globalization;
using YamlDotNet.Core;
using YamlDotNet.RepresentationModel;

namespace CodeGen;

/// <summary>yml 이 틀렸다. <see cref="Where"/>는 "Shared/Schema/packet.yml:12" 처럼 파일:줄.</summary>
public sealed class SchemaException(string where, string message) : Exception($"{where}: {message}")
{
    public string Where { get; } = where;
}

public sealed record TypeInfo(string Name, string Cpp, string Cs, Int64 Min, Int64 Max, bool IsInteger, bool IsSize)
{
    public static readonly IReadOnlyDictionary<string, TypeInfo> AllTypes = new Dictionary<string, TypeInfo>
    {
        ["int8"] = new("int8", "int8_t", "sbyte", SByte.MinValue, SByte.MaxValue, true, false),
        ["uint8"] = new("uint8", "uint8_t", "byte", Byte.MinValue, Byte.MaxValue, true, false),
        ["int16"] = new("int16", "int16_t", "short", Int16.MinValue, Int16.MaxValue, true, false),
        ["uint16"] = new("uint16", "uint16_t", "ushort", UInt16.MinValue, UInt16.MaxValue, true, false),
        ["int32"] = new("int32", "int32_t", "int", Int32.MinValue, Int32.MaxValue, true, false),
        ["uint32"] = new("uint32", "uint32_t", "uint", UInt32.MinValue, UInt32.MaxValue, true, false),
        ["int64"] = new("int64", "int64_t", "long", Int64.MinValue, Int64.MaxValue, true, false),
        // C++ size_t(상한·개수) / C# int(컬렉션 크기·인덱스가 int 라서). 두 쪽에 다 맞게 int 범위로 막는다.
        ["size"] = new("size", "size_t", "int", 0, Int32.MaxValue, true, true),
        ["float"] = new("float", "float", "float", 0, 0, false, false),
    };
}

/// <summary><see cref="Payload"/>는 태스크 본문 구조체 이름(task.yml 의 ETaskType, 없으면 null).</summary>
public sealed record ValueDef(string Name, Int64 Value, bool IsHex, Int32 HexDigits, string? Doc, bool IsInCs,
                              string Where,
                              string? Payload = null, string? PayloadWhere = null);

public sealed record GroupDef(string? Name, string? Doc, (Int64 Min, Int64 Max)? Range, bool IsInCs,
    List<ValueDef> Values,
    string Where);

public sealed record EnumDef(
    string Name, string? CsName, bool HasCsConsts, TypeInfo Type, bool HasCppGlobalUsing, string? Doc,
    List<(Int64 Value, string Where)> ReservedValues, List<GroupDef> Groups, string Where, bool HasCppValues = false,
    bool HasCppNames = false)
{
    public IEnumerable<ValueDef> Values => Groups.SelectMany(group => group.Values);
}

public sealed record ConstDef(
    string Name, TypeInfo Type, string? CppType, string? Literal, string? Expr, string? Doc,
    bool IsInCpp, string? CsClass, string? CsName, string Where)
{
    public string CppName => "k" + Name;
    public bool IsInCs => CsClass is not null;
    public string CsQualified => $"{CsClass}.{CsName}";
}

public sealed record CsClassDef(string Name, bool IsStatic, string? Doc, string Where);

/// <summary>C++ <c>Core::StrongId</c>. C# 에는 밑 타입 그대로 나간다.</summary>
public sealed record IdDef(string Name, TypeInfo Type, string? Doc, string Where);

/// <summary>
/// <see cref="TypeText"/>는 yml 에 적은 그대로이고 뜻은 <see cref="WireModel"/>이 푼다.
/// <see cref="Max"/>는 목록 개수·문자열 바이트 상한(<see cref="MaxName"/>을 주면 상수로도 나간다).
/// </summary>
public sealed record FieldDef(
    string Name, string TypeText, string? Doc, Int64? Max, string? MaxName, string? MaxDoc, string? Default,
    string Where, string TypeWhere);

/// <summary>id 가 여럿이면 C++ 은 <c>template &lt;PacketId&gt;</c> 하나 + id 마다 using(<see cref="IsTemplate"/>).</summary>
public sealed record StructDef(
    string Name, string? CsName, bool IsPacket, List<(string Name, string Where)> Ids, bool IsTemplate, string? Doc,
    List<FieldDef> Fields, bool HasCppEquality, string? CppValidBy, string Where);

/// <summary>
/// <see cref="Cpp"/>·<see cref="Cs"/>는 필드 이름(null = 기본 이름), <see cref="IsInCpp"/>·<see cref="IsInCs"/>이 false 면 그 언어는
/// 이 열을 읽지 않는다.
/// </summary>
public sealed record ColumnDef(
    string Name, string TypeText, string? Doc, bool IsInCpp, string? Cpp, bool IsInCs, string? Cs,
    (string Text, string Where)? Min, (string Text, string Where)? Max, (string Text, string Where)? MinCount,
    (string Text, string Where)? MaxCount,
    bool IsUnique, string? Label, string? Names, string? Default, string? Empty, bool IsOptional, string? With,
    string? Ref,
    string Where, string TypeWhere);

/// <summary>표의 언어별 설정(cpp·cs 맵). <see cref="SpecType"/>이 있으면 공개 타입은 사람 코드 타입이고 행은 그 재료다.</summary>
public sealed record TableLangDef(string Row, string? SpecType, string? SpecKey, List<string> Hooks, string Where);

/// <summary><see cref="Cpp"/>·<see cref="Cs"/>가 null 이면 그 언어에 만들지 않는다.</summary>
public sealed record TableDef(
    string Name, string Csv, string Table, string? Key, string? KeyDup, string? RefNoun, string? Doc,
    (string Name, string Text, string? Doc, string Where)? TestDefault, TableLangDef? Cpp, TableLangDef? Cs,
    List<ColumnDef> Columns, string Where);

/// <summary><see cref="OutputName"/>은 파일 이름의 PascalCase(packet.yml → Packet).</summary>
public sealed record SchemaFile(
    string RelPath, string OutputName, List<EnumDef> Enums, List<ConstDef> Consts,
    List<string> CppIncludes, List<CsClassDef> CsClasses)
{
    public List<IdDef> Ids { get; } = [];

    /// <summary>패킷이 아닌 구조체. 패킷보다 먼저 나간다.</summary>
    public List<StructDef> Structs { get; } = [];

    public List<StructDef> Packets { get; } = [];

    public IEnumerable<StructDef> AllStructs => Structs.Concat(Packets);

    /// <summary>표가 있는 파일은 표만 둔다(출력이 GameData 하나).</summary>
    public List<TableDef> Tables { get; } = [];
}

/// <summary>
/// yml 을 읽어 <see cref="SchemaFile"/>로 만든다. 모양(모르는 키, 빠진 키, 숫자 형식)만 보고 값끼리의 검사는 <see cref="Validator"/>가 한다.
/// 줄 번호를 남기려고 객체 매핑 대신 노드 트리(RepresentationModel)를 직접 읽는다.
/// </summary>
public static class SchemaLoader
{
    public static SchemaFile Load(string fullPath, string relPath)
    {
        var yamlDocuments = new YamlStream();
        try
        {
            using var reader = new StreamReader(fullPath);
            yamlDocuments.Load(reader);
        }
        catch (YamlException e)
        {
            throw new SchemaException($"{relPath}:{e.Start.Line}", $"yml 형식 오류: {e.Message}");
        }

        if (yamlDocuments.Documents.Count != 1
            || yamlDocuments.Documents[0].RootNode is not YamlMappingNode rootEntries)
        {
            throw new SchemaException(relPath, "맨 위가 맵 하나여야 한다");
        }

        var ctx = new Ctx(relPath);
        ctx.Keys(rootEntries, "enums", "consts", "cppIncludes", "csClasses", "ids", "structs", "packets", "tables");
        var file = new SchemaFile(relPath, OutputName(relPath), [], [], [], []);

        if (ctx.Opt(rootEntries, "enums") is { } enums)
        {
            foreach (var node in ctx.Seq(enums))
            {
                file.Enums.Add(LoadEnum(ctx, ctx.Map(node)));
            }
        }

        if (ctx.Opt(rootEntries, "consts") is { } consts)
        {
            foreach (var node in ctx.Seq(consts))
            {
                file.Consts.Add(LoadConst(ctx, ctx.Map(node)));
            }
        }

        if (ctx.Opt(rootEntries, "ids") is { } ids)
        {
            LoadIds(ctx, ids, file);
        }

        if (ctx.Opt(rootEntries, "structs") is { } structs)
        {
            foreach (var node in ctx.Seq(structs))
            {
                file.Structs.Add(LoadStruct(ctx, ctx.Map(node), isPacket: false));
            }
        }

        if (ctx.Opt(rootEntries, "packets") is { } packets)
        {
            foreach (var node in ctx.Seq(packets))
            {
                file.Packets.Add(LoadStruct(ctx, ctx.Map(node), isPacket: true));
            }
        }

        if (ctx.Opt(rootEntries, "tables") is { } tables)
        {
            foreach (var node in ctx.Seq(tables))
            {
                file.Tables.Add(LoadTable(ctx, ctx.Map(node)));
            }
        }

        if (ctx.Opt(rootEntries, "cppIncludes") is { } includes)
        {
            file.CppIncludes.AddRange(ctx.Seq(includes).Select(ctx.Str));
        }

        if (ctx.Opt(rootEntries, "csClasses") is { } classes)
        {
            LoadCsClasses(ctx, classes, file);
        }

        return file;
    }

    private static void LoadIds(Ctx ctx, YamlNode ids, SchemaFile file)
    {
        foreach (var node in ctx.Seq(ids))
        {
            var entries = ctx.Map(node);
            ctx.Keys(entries, "name", "type", "doc");
            var name = ctx.Str(ctx.Req(entries, "name"));
            var type = ctx.Type(ctx.Req(entries, "type"));
            if (!type.IsInteger || type.IsSize)
            {
                throw new SchemaException(ctx.At(entries), $"{name}: id 밑 타입은 정수(int8~int64)여야 한다({type.Name})");
            }

            file.Ids.Add(new IdDef(name, type, ctx.OptStr(entries, "doc"), ctx.At(entries)));
        }
    }

    private static void LoadCsClasses(Ctx ctx, YamlNode classes, SchemaFile file)
    {
        foreach (var (keyNode, valueNode) in ctx.Map(classes).Children)
        {
            var name = ctx.Str(keyNode);
            string kind;
            string? doc = null;
            if (valueNode is YamlMappingNode entries)
            {
                ctx.Keys(entries, "kind", "doc");
                kind = ctx.Str(ctx.Req(entries, "kind"));
                doc = ctx.OptStr(entries, "doc");
            }
            else
            {
                kind = ctx.Str(valueNode);
            }

            if (kind is not ("static" or "instance"))
            {
                throw new SchemaException(ctx.At(valueNode),
                    $"csClasses.{name}: kind 는 static 또는 instance 다({kind})");
            }

            file.CsClasses.Add(new CsClassDef(name, kind == "static", doc, ctx.At(keyNode)));
        }
    }

    private static string OutputName(string relPath)
    {
        var stem = Path.GetFileNameWithoutExtension(relPath);
        return string.Concat(stem.Split(['-', '_', '.'], StringSplitOptions.RemoveEmptyEntries)
            .Select(part => char.ToUpperInvariant(part[0]) + part[1..]));
    }

    private static EnumDef LoadEnum(Ctx ctx, YamlMappingNode entries)
    {
        ctx.Keys(entries, "name", "cs", "csConsts", "type", "cppGlobalUsing", "cppValues", "cppNames", "doc",
            "reserved",
            "groups", "values");
        var name = ctx.Str(ctx.Req(entries, "name"));
        var where = ctx.At(entries);
        var type = ctx.Type(ctx.Req(entries, "type"));
        if (!type.IsInteger || type.IsSize)
        {
            throw new SchemaException(where, $"{name}: 열거형 밑 타입은 정수(int8~int64)여야 한다({type.Name})");
        }

        var csName = ctx.CsTarget(entries, name);
        var reservedValues = ctx.Opt(entries, "reserved") is { } reservedNode
            ? ctx.Seq(reservedNode).Select(node => (ctx.Int(node).Value, ctx.At(node))).ToList()
            : [];

        var groups = new List<GroupDef>();
        var groupsNode = ctx.Opt(entries, "groups");
        var valuesNode = ctx.Opt(entries, "values");
        if ((groupsNode is null) == (valuesNode is null))
        {
            throw new SchemaException(where, $"{name}: groups 와 values 중 하나만 쓴다");
        }

        if (valuesNode is not null)
        {
            groups.Add(new GroupDef(null, null, null, true, LoadValues(ctx, valuesNode), where));
        }
        else
        {
            foreach (var node in ctx.Seq(groupsNode!))
            {
                var groupEntries = ctx.Map(node);
                ctx.Keys(groupEntries, "name", "doc", "range", "cs", "values");
                (Int64, Int64)? range = null;
                if (ctx.Opt(groupEntries, "range") is { } rangeNode)
                {
                    var bounds = ctx.Seq(rangeNode).Select(ctx.Int).ToList();
                    if (bounds.Count != 2 || bounds[0].Value > bounds[1].Value)
                    {
                        throw new SchemaException(ctx.At(rangeNode), $"{name}: range 는 [작은 값, 큰 값] 두 개다");
                    }

                    range = (bounds[0].Value, bounds[1].Value);
                }

                groups.Add(new GroupDef(
                    ctx.OptStr(groupEntries, "name"), ctx.OptStr(groupEntries, "doc"), range,
                    ctx.OptBool(groupEntries, "cs", true),
                    LoadValues(ctx, ctx.Req(groupEntries, "values")), ctx.At(groupEntries)));
            }
        }

        return new EnumDef(name, csName, ctx.OptBool(entries, "csConsts", false), type,
            ctx.OptBool(entries, "cppGlobalUsing", false),
            ctx.OptStr(entries, "doc"), reservedValues, groups, where, ctx.OptBool(entries, "cppValues", false),
            ctx.OptBool(entries, "cppNames", false));
    }

    // 구조체·패킷 하나. 모양만 보고(키·형식), 타입 이름 풀기와 값 검사는 WireModel 이 한다.
    private static StructDef LoadStruct(Ctx ctx, YamlMappingNode entries, bool isPacket)
    {
        if (isPacket)
        {
            ctx.Keys(entries, "name", "ids", "cs", "doc", "fields");
        }
        else
        {
            ctx.Keys(entries, "name", "cs", "doc", "fields", "cppEquality", "cppValidBy");
        }

        var name = ctx.Str(ctx.Req(entries, "name"));
        var where = ctx.At(entries);
        var csName = ctx.CsTarget(entries, name) is { } target ? (target == "true" ? name : target) : null;
        var ids = new List<(string, string)>();
        var isTemplate = false;
        if (isPacket)
        {
            var idsNode = ctx.Opt(entries, "ids");
            if (idsNode is not null)
            {
                ids.AddRange(ctx.Seq(idsNode).Select(node => (ctx.Str(node), ctx.At(node))));
                isTemplate = true;
                if (ids.Count < 2)
                {
                    throw new SchemaException(ctx.At(idsNode), $"{name}: ids 는 두 개 이상이다(하나면 ids 없이 패킷 이름이 id)");
                }
            }
            else
            {
                ids.Add((name, where));
            }
        }

        var fields = new List<FieldDef>();
        if (ctx.Opt(entries, "fields") is { } fieldsNode)
        {
            foreach (var item in ctx.Seq(fieldsNode))
            {
                var fieldEntries = ctx.Map(item);
                ctx.Keys(fieldEntries, "name", "type", "doc", "max", "maxName", "maxDoc", "default");
                var typeNode = ctx.Req(fieldEntries, "type");
                Int64? max = ctx.Opt(fieldEntries, "max") is { } maxNode ? ctx.Int(maxNode).Value : null;
                fields.Add(new FieldDef(ctx.Str(ctx.Req(fieldEntries, "name")), ctx.Str(typeNode).Replace(" ", ""),
                    ctx.OptStr(fieldEntries, "doc"),
                    max, ctx.OptStr(fieldEntries, "maxName"), ctx.OptStr(fieldEntries, "maxDoc"),
                    ctx.OptStr(fieldEntries, "default"),
                    ctx.At(fieldEntries), ctx.At(typeNode)));
            }
        }

        return new StructDef(name, csName, isPacket, ids, isTemplate, ctx.OptStr(entries, "doc"), fields,
            !isPacket && ctx.OptBool(entries, "cppEquality", false),
            isPacket ? null : ctx.OptStr(entries, "cppValidBy"), where);
    }

    // 데이터 테이블 하나. 모양만 보고(키·형식), 타입·범위·참조 검사는 DataModel 이 한다.
    private static TableDef LoadTable(Ctx ctx, YamlMappingNode entries)
    {
        ctx.Keys(entries, "name", "csv", "table", "key", "keyDup", "refNoun", "doc", "testDefault", "cpp", "cs",
            "columns");
        var name = ctx.Str(ctx.Req(entries, "name"));
        var where = ctx.At(entries);
        (string, string, string?, string)? testDefault = null;
        if (ctx.Opt(entries, "testDefault") is { } testNode)
        {
            var testEntries = ctx.Map(testNode);
            ctx.Keys(testEntries, "name", "text", "doc");
            testDefault = (ctx.Str(ctx.Req(testEntries, "name")), ctx.Str(ctx.Req(testEntries, "text")),
                ctx.OptStr(testEntries, "doc"), ctx.At(testEntries));
        }

        var columns = new List<ColumnDef>();
        foreach (var item in ctx.Seq(ctx.Req(entries, "columns")))
        {
            var columnEntries = ctx.Map(item);
            ctx.Keys(columnEntries, "name", "type", "doc", "cpp", "cs", "min", "max", "minCount", "maxCount", "unique",
                "label",
                "names",
                "default", "empty", "optional", "with", "ref");
            var typeNode = ctx.Req(columnEntries, "type");
            var (isInCpp, cpp) = LangName(ctx, columnEntries, "cpp");
            var (isInCs, cs) = LangName(ctx, columnEntries, "cs");
            columns.Add(new ColumnDef(
                ctx.Str(ctx.Req(columnEntries, "name")), ctx.Str(typeNode).Replace(" ", ""),
                ctx.OptStr(columnEntries, "doc"), isInCpp, cpp,
                isInCs, cs,
                Located(ctx, columnEntries, "min"), Located(ctx, columnEntries, "max"),
                Located(ctx, columnEntries, "minCount"),
                Located(ctx, columnEntries, "maxCount"),
                ctx.OptBool(columnEntries, "unique", false), ctx.OptStr(columnEntries, "label"),
                ctx.OptStr(columnEntries, "names"),
                ctx.OptStr(columnEntries, "default"),
                ctx.OptStr(columnEntries, "empty"), ctx.OptBool(columnEntries, "optional", false),
                ctx.OptStr(columnEntries, "with"),
                ctx.OptStr(columnEntries, "ref"),
                ctx.At(columnEntries), ctx.At(typeNode)));
        }

        return new TableDef(name, ctx.Str(ctx.Req(entries, "csv")), ctx.Str(ctx.Req(entries, "table")),
            ctx.OptStr(entries, "key"),
            ctx.OptStr(entries, "keyDup"), ctx.OptStr(entries, "refNoun"), ctx.OptStr(entries, "doc"), testDefault,
            LoadTableLang(ctx, entries, "cpp"), LoadTableLang(ctx, entries, "cs"), columns, where);

        static (bool On, string? Name) LangName(Ctx ctx, YamlMappingNode columnEntries, string key) =>
            ctx.OptStr(columnEntries, key) switch
            {
                null => (true, null),
                "false" => (false, null),
                "true" => (true, null),
                var text => (true, text),
            };

        static (string, string)? Located(Ctx ctx, YamlMappingNode columnEntries, string key) =>
            ctx.Opt(columnEntries, key) is { } node ? (ctx.Str(node), ctx.At(node)) : null;
    }

    // 표의 cpp·cs 키: false 면 null(만들지 않는다), 맵이면 row·spec·hooks.
    private static TableLangDef? LoadTableLang(Ctx ctx, YamlMappingNode tableEntries, string key)
    {
        var node = ctx.Req(tableEntries, key);
        if (node is YamlScalarNode { Value: "false" })
        {
            return null;
        }

        var entries = ctx.Map(node);
        ctx.Keys(entries, "row", "spec", "hooks");
        string? specType = null;
        string? specKey = null;
        if (ctx.Opt(entries, "spec") is { } specNode)
        {
            if (specNode is YamlMappingNode specEntries)
            {
                ctx.Keys(specEntries, "type", "key");
                specType = ctx.Str(ctx.Req(specEntries, "type"));
                specKey = ctx.Str(ctx.Req(specEntries, "key"));
            }
            else
            {
                specType = ctx.Str(specNode);
            }
        }

        var hooks = ctx.Opt(entries, "hooks") is { } hooksNode ? ctx.Seq(hooksNode).Select(ctx.Str).ToList() : [];
        return new TableLangDef(ctx.Str(ctx.Req(entries, "row")), specType, specKey, hooks, ctx.At(entries));
    }

    private static List<ValueDef> LoadValues(Ctx ctx, YamlNode node)
    {
        var values = new List<ValueDef>();
        foreach (var item in ctx.Seq(node))
        {
            var entries = ctx.Map(item);
            ctx.Keys(entries, "name", "value", "doc", "cs", "payload");
            var (value, isHex, digits) = ctx.Int(ctx.Req(entries, "value"));
            var payloadNode = ctx.Opt(entries, "payload");
            values.Add(new ValueDef(ctx.Str(ctx.Req(entries, "name")), value, isHex, digits, ctx.OptStr(entries, "doc"),
                ctx.OptBool(entries, "cs", true), ctx.At(entries),
                payloadNode is null ? null : ctx.Str(payloadNode), payloadNode is null ? null : ctx.At(payloadNode)));
        }

        return values;
    }

    private static ConstDef LoadConst(Ctx ctx, YamlMappingNode entries)
    {
        ctx.Keys(entries, "name", "type", "cppType", "value", "expr", "doc", "cs", "cpp");
        var name = ctx.Str(ctx.Req(entries, "name"));
        var where = ctx.At(entries);
        var type = ctx.Type(ctx.Req(entries, "type"));
        var literalNode = ctx.Opt(entries, "value");
        var expr = ctx.OptStr(entries, "expr");
        if ((literalNode is null) == (expr is null))
        {
            throw new SchemaException(where, $"{name}: value 와 expr 중 하나만 쓴다");
        }

        string? literal = null;
        if (literalNode is not null)
        {
            literal = ctx.Str(literalNode);
            if (type.IsInteger)
            {
                ctx.Int(literalNode);
            }
            else if (!double.TryParse(literal, NumberStyles.Float, CultureInfo.InvariantCulture, out var number)
                || !float.IsFinite((float)number))
            {
                throw new SchemaException(ctx.At(literalNode), $"{name}: float 값이 아니다({literal})");
            }
        }

        string? csClass = null;
        string? csName = null;
        if (ctx.CsTarget(entries, name) is { } target)
        {
            var dot = target.IndexOf('.');
            (csClass, csName) = dot < 0 ? (target, name) : (target[..dot], target[(dot + 1)..]);
        }

        return new ConstDef(name, type, ctx.OptStr(entries, "cppType"), literal, expr, ctx.OptStr(entries, "doc"),
            ctx.OptBool(entries, "cpp", true), csClass, csName, where);
    }

    /// <summary>노드 읽기 도우미. 틀리면 파일:줄과 함께 <see cref="SchemaException"/>.</summary>
    private sealed class Ctx(string relPath)
    {
        public string At(YamlNode node) => $"{relPath}:{node.Start.Line}";

        public void Keys(YamlMappingNode entries, params string[] allowedKeys)
        {
            foreach (var key in entries.Children.Keys)
            {
                var name = Str(key);
                if (!allowedKeys.Contains(name))
                {
                    throw new SchemaException(At(key), $"모르는 키 '{name}'(쓸 수 있는 키: {string.Join(", ", allowedKeys)})");
                }
            }
        }

        public YamlNode? Opt(YamlMappingNode entries, string key) =>
            entries.Children.TryGetValue(new YamlScalarNode(key), out var node) ? node : null;

        public YamlNode Req(YamlMappingNode entries, string key) =>
            Opt(entries, key) ?? throw new SchemaException(At(entries), $"'{key}' 가 없다");

        public YamlMappingNode Map(YamlNode node) =>
            node as YamlMappingNode ?? throw new SchemaException(At(node), "맵이어야 한다");

        public IEnumerable<YamlNode> Seq(YamlNode node) =>
            (node as YamlSequenceNode ?? throw new SchemaException(At(node), "목록이어야 한다")).Children;

        public string Str(YamlNode node) =>
            (node as YamlScalarNode)?.Value ?? throw new SchemaException(At(node), "값(문자열·숫자)이어야 한다");

        public string? OptStr(YamlMappingNode entries, string key) =>
            Opt(entries, key) is { } node ? Str(node).TrimEnd() : null;

        public bool OptBool(YamlMappingNode entries, string key, bool fallback)
        {
            if (Opt(entries, key) is not { } node)
            {
                return fallback;
            }

            return Str(node) switch
            {
                "true" => true,
                "false" => false,
                var other => throw new SchemaException(At(node), $"'{key}' 는 true/false 다({other})"),
            };
        }

        public TypeInfo Type(YamlNode node) =>
            TypeInfo.AllTypes.TryGetValue(Str(node), out var type)
                ? type
                : throw new SchemaException(At(node),
                $"모르는 타입 '{Str(node)}'(쓸 수 있는 것: {string.Join(", ", TypeInfo.AllTypes.Keys)})");

        /// <summary>정수 하나. 10진(부호 가능) 또는 0x16진. 16진이면 출력도 같은 자릿수 16진으로 쓴다.</summary>
        public (Int64 Value, bool Hex, Int32 Digits) Int(YamlNode node)
        {
            var text = Str(node);
            if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
                && Int64.TryParse(text[2..], NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var hex)
                && text.Length > 2)
            {
                return (hex, true, text.Length - 2);
            }

            if (Int64.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var value))
            {
                return (value, false, 0);
            }

            throw new SchemaException(At(node), $"정수가 아니다({text})");
        }

        /// <summary>cs 키: 없으면 오류(빠뜨림을 막으려고 명시하게 한다), false 면 null, 아니면 그 문자열.</summary>
        public string? CsTarget(YamlMappingNode entries, string name)
        {
            var node = Opt(entries, "cs")
                ?? throw new SchemaException(At(entries), $"{name}: 'cs' 가 없다(C# 이름, 만들지 않으면 false)");
            var text = Str(node);
            return text == "false" ? null : text;
        }
    }
}
