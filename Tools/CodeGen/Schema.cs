using System.Globalization;
using YamlDotNet.Core;
using YamlDotNet.RepresentationModel;

namespace CodeGen;

/// <summary>yml 이 틀렸다. <see cref="Where"/>는 "Shared/Schema/packet.yml:12" 처럼 파일:줄.</summary>
public sealed class SchemaException(string where, string message) : Exception($"{where}: {message}")
{
    public string Where { get; } = where;
}

/// <summary>밑 타입 하나. 정수는 범위(<see cref="Min"/>~<see cref="Max"/>)를 검사한다.</summary>
public sealed record TypeInfo(string Name, string Cpp, string Cs, long Min, long Max, bool IsInteger, bool IsSize)
{
    public static readonly IReadOnlyDictionary<string, TypeInfo> All = new Dictionary<string, TypeInfo>
    {
        ["int8"] = new("int8", "int8_t", "sbyte", sbyte.MinValue, sbyte.MaxValue, true, false),
        ["uint8"] = new("uint8", "uint8_t", "byte", byte.MinValue, byte.MaxValue, true, false),
        ["int16"] = new("int16", "int16_t", "short", short.MinValue, short.MaxValue, true, false),
        ["uint16"] = new("uint16", "uint16_t", "ushort", ushort.MinValue, ushort.MaxValue, true, false),
        ["int32"] = new("int32", "int32_t", "int", int.MinValue, int.MaxValue, true, false),
        ["uint32"] = new("uint32", "uint32_t", "uint", uint.MinValue, uint.MaxValue, true, false),
        ["int64"] = new("int64", "int64_t", "long", long.MinValue, long.MaxValue, true, false),
        // C++ size_t(상한·개수) / C# int(컬렉션 크기·인덱스가 int 라서). 두 쪽에 다 맞게 int 범위로 막는다.
        ["size"] = new("size", "size_t", "int", 0, int.MaxValue, true, true),
        ["float"] = new("float", "float", "float", 0, 0, false, false),
    };
}

/// <summary>열거자 하나. <see cref="Payload"/>는 태스크 본문 구조체 이름(task.yml 의 ETaskType, 없으면 null, 검사는 <see cref="WireModel"/>).</summary>
public sealed record ValueDef(string Name, long Value, bool Hex, int HexDigits, string? Doc, bool Alias, bool Cs, string Where,
                              string? Payload = null, string? PayloadWhere = null);

public sealed record GroupDef(string? Name, string? Doc, (long Min, long Max)? Range, bool Cs, List<ValueDef> Values, string Where);

public sealed record EnumDef(
    string Name, string? CsName, bool CsConsts, TypeInfo Type, bool CppGlobalUsing, string? Doc,
    List<(long Value, string Where)> Reserved, List<GroupDef> Groups, string Where, bool CppNameTable = false)
{
    public IEnumerable<ValueDef> Values => Groups.SelectMany(group => group.Values);
}

public sealed record ConstDef(
    string Name, TypeInfo Type, string? CppType, string? Literal, string? Expr, string? Doc,
    bool Cpp, string? CsClass, string? CsName, string Where)
{
    public string CppName => "k" + Name;
    public bool Cs => CsClass is not null;
    public string CsQualified => $"{CsClass}.{CsName}";
}

public sealed record CsClassDef(string Name, bool IsStatic, string? Doc, string Where);

/// <summary>타입 있는 id(C++ <c>Core::StrongId</c>). C# 에는 밑 타입 그대로 나간다(따로 만들지 않는다).</summary>
public sealed record IdDef(string Name, TypeInfo Type, string? Doc, string Where);

/// <summary>
/// 구조체·패킷의 필드 하나. <see cref="TypeText"/>는 yml 에 적은 그대로(int32·string·bytes·id·enum·구조체 이름·list&lt;T&gt;)이고
/// 뜻은 <see cref="WireModel"/>이 푼다. <see cref="Max"/>는 목록 개수 상한(이름 <see cref="MaxName"/>을 주면 상수로도 나간다).
/// </summary>
public sealed record FieldDef(
    string Name, string TypeText, string? Doc, long? Max, string? MaxName, string? MaxDoc, string? Default, string Where, string TypeWhere);

/// <summary>
/// 직렬화 구조체 하나(<c>SERIALIZE_FIELDS</c>). <see cref="IsPacket"/>면 <see cref="Ids"/>(PacketId 열거자 이름)가 있고 kPacketId 를 갖는다.
/// id 가 여럿이면 C++ 은 <c>template &lt;PacketId&gt;</c> 하나 + id 마다 using(<see cref="Template"/>).
/// </summary>
public sealed record StructDef(
    string Name, string? CsName, bool IsPacket, List<(string Name, string Where)> Ids, bool Template, string? Doc,
    List<FieldDef> Fields, bool CppEquality, string? CppValidBy, string Where);

/// <summary>
/// 데이터 테이블(csv) 열 하나(3단계 game_data). 값 검사와 타입 풀기는 <see cref="DataModel"/>이 한다. <see cref="Cpp"/>·<see cref="Cs"/>는
/// 필드 이름(null = 기본 이름), <see cref="CppOn"/>·<see cref="CsOn"/>이 false 면 그 언어는 이 열을 읽지 않는다.
/// </summary>
public sealed record ColumnDef(
    string Name, string TypeText, string? Doc, bool CppOn, string? Cpp, bool CsOn, string? Cs,
    (string Text, string Where)? Min, (string Text, string Where)? Max, (string Text, string Where)? MinCount, (string Text, string Where)? MaxCount,
    bool Unique, string? Label, string? Names, string? Default, string? Empty, bool Optional, string? With, string? Ref, string? None,
    string Where, string TypeWhere);

/// <summary>표의 언어별 설정(cpp·cs 맵). <see cref="SpecType"/>이 있으면 공개 타입은 사람 코드 타입이고 행은 그 재료다.</summary>
public sealed record TableLangDef(string Row, string? SpecType, string? SpecKey, List<string> Hooks, string Where);

/// <summary>데이터 테이블 하나(csv 파일 하나). <see cref="Cpp"/>·<see cref="Cs"/>가 null 이면 그 언어에 만들지 않는다.</summary>
public sealed record TableDef(
    string Name, string Csv, string Table, string? Key, string? KeyDup, string? RefNoun, string? Doc,
    (string Name, string Text, string? Doc, string Where)? TestDefault, TableLangDef? Cpp, TableLangDef? Cs, List<ColumnDef> Columns, string Where);

/// <summary>yml 파일 하나. 출력 파일 이름은 <see cref="OutputName"/>(파일 이름을 PascalCase 로: packet.yml → Packet).</summary>
public sealed record SchemaFile(
    string RelPath, string OutputName, List<EnumDef> Enums, List<ConstDef> Consts,
    List<string> CppIncludes, List<CsClassDef> CsClasses)
{
    public List<IdDef> Ids { get; } = [];

    /// <summary>패킷이 아닌 구조체(패킷 필드로 쓰는 데이터). yml 순서 그대로, 패킷보다 먼저 나간다.</summary>
    public List<StructDef> Structs { get; } = [];

    public List<StructDef> Packets { get; } = [];

    public IEnumerable<StructDef> AllStructs => Structs.Concat(Packets);

    /// <summary>데이터 테이블(3단계). 이 파일은 표만 둔다(출력이 C++ ZoneServer Data/Gen 과 C# Net/Gen 의 GameData).</summary>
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
        var stream = new YamlStream();
        try
        {
            using var reader = new StreamReader(fullPath);
            stream.Load(reader);
        }
        catch (YamlException e)
        {
            throw new SchemaException($"{relPath}:{e.Start.Line}", $"yml 형식 오류: {e.Message}");
        }

        if (stream.Documents.Count != 1 || stream.Documents[0].RootNode is not YamlMappingNode root)
        {
            throw new SchemaException(relPath, "맨 위가 맵 하나여야 한다");
        }

        var ctx = new Ctx(relPath);
        ctx.Keys(root, "enums", "consts", "cppIncludes", "csClasses", "ids", "structs", "packets", "tables");
        var file = new SchemaFile(relPath, OutputName(relPath), [], [], [], []);

        if (ctx.Opt(root, "enums") is { } enums)
        {
            foreach (var node in ctx.Seq(enums))
            {
                file.Enums.Add(LoadEnum(ctx, ctx.Map(node)));
            }
        }

        if (ctx.Opt(root, "consts") is { } consts)
        {
            foreach (var node in ctx.Seq(consts))
            {
                file.Consts.Add(LoadConst(ctx, ctx.Map(node)));
            }
        }

        if (ctx.Opt(root, "ids") is { } ids)
        {
            foreach (var node in ctx.Seq(ids))
            {
                var map = ctx.Map(node);
                ctx.Keys(map, "name", "type", "doc");
                var name = ctx.Str(ctx.Req(map, "name"));
                var type = ctx.Type(ctx.Req(map, "type"));
                if (!type.IsInteger || type.IsSize)
                {
                    throw new SchemaException(ctx.At(map), $"{name}: id 밑 타입은 정수(int8~int64)여야 한다({type.Name})");
                }

                file.Ids.Add(new IdDef(name, type, ctx.OptStr(map, "doc"), ctx.At(map)));
            }
        }

        if (ctx.Opt(root, "structs") is { } structs)
        {
            foreach (var node in ctx.Seq(structs))
            {
                file.Structs.Add(LoadStruct(ctx, ctx.Map(node), packet: false));
            }
        }

        if (ctx.Opt(root, "packets") is { } packets)
        {
            foreach (var node in ctx.Seq(packets))
            {
                file.Packets.Add(LoadStruct(ctx, ctx.Map(node), packet: true));
            }
        }

        if (ctx.Opt(root, "tables") is { } tables)
        {
            foreach (var node in ctx.Seq(tables))
            {
                file.Tables.Add(LoadTable(ctx, ctx.Map(node)));
            }
        }

        if (ctx.Opt(root, "cppIncludes") is { } includes)
        {
            file.CppIncludes.AddRange(ctx.Seq(includes).Select(ctx.Str));
        }

        if (ctx.Opt(root, "csClasses") is { } classes)
        {
            foreach (var (keyNode, valueNode) in ctx.Map(classes).Children)
            {
                var name = ctx.Str(keyNode);
                string kind;
                string? doc = null;
                if (valueNode is YamlMappingNode map)
                {
                    ctx.Keys(map, "kind", "doc");
                    kind = ctx.Str(ctx.Req(map, "kind"));
                    doc = ctx.OptStr(map, "doc");
                }
                else
                {
                    kind = ctx.Str(valueNode);
                }

                if (kind is not ("static" or "instance"))
                {
                    throw new SchemaException(ctx.At(valueNode), $"csClasses.{name}: kind 는 static 또는 instance 다({kind})");
                }

                file.CsClasses.Add(new CsClassDef(name, kind == "static", doc, ctx.At(keyNode)));
            }
        }

        return file;
    }

    private static string OutputName(string relPath)
    {
        var stem = Path.GetFileNameWithoutExtension(relPath);
        return string.Concat(stem.Split(['-', '_', '.'], StringSplitOptions.RemoveEmptyEntries)
            .Select(part => char.ToUpperInvariant(part[0]) + part[1..]));
    }

    private static EnumDef LoadEnum(Ctx ctx, YamlMappingNode map)
    {
        ctx.Keys(map, "name", "cs", "csConsts", "type", "cppGlobalUsing", "cppNameTable", "doc", "reserved", "groups", "values");
        var name = ctx.Str(ctx.Req(map, "name"));
        var where = ctx.At(map);
        var type = ctx.Type(ctx.Req(map, "type"));
        if (!type.IsInteger || type.IsSize)
        {
            throw new SchemaException(where, $"{name}: 열거형 밑 타입은 정수(int8~int64)여야 한다({type.Name})");
        }

        var csName = ctx.CsTarget(map, name);
        var reserved = ctx.Opt(map, "reserved") is { } reservedNode
            ? ctx.Seq(reservedNode).Select(node => (ctx.Int(node).Value, ctx.At(node))).ToList()
            : [];

        var groups = new List<GroupDef>();
        var groupsNode = ctx.Opt(map, "groups");
        var valuesNode = ctx.Opt(map, "values");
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
                var groupMap = ctx.Map(node);
                ctx.Keys(groupMap, "name", "doc", "range", "cs", "values");
                (long, long)? range = null;
                if (ctx.Opt(groupMap, "range") is { } rangeNode)
                {
                    var pair = ctx.Seq(rangeNode).Select(ctx.Int).ToList();
                    if (pair.Count != 2 || pair[0].Value > pair[1].Value)
                    {
                        throw new SchemaException(ctx.At(rangeNode), $"{name}: range 는 [작은 값, 큰 값] 두 개다");
                    }

                    range = (pair[0].Value, pair[1].Value);
                }

                groups.Add(new GroupDef(
                    ctx.OptStr(groupMap, "name"), ctx.OptStr(groupMap, "doc"), range, ctx.OptBool(groupMap, "cs", true),
                    LoadValues(ctx, ctx.Req(groupMap, "values")), ctx.At(groupMap)));
            }
        }

        return new EnumDef(name, csName, ctx.OptBool(map, "csConsts", false), type, ctx.OptBool(map, "cppGlobalUsing", false),
            ctx.OptStr(map, "doc"), reserved, groups, where, ctx.OptBool(map, "cppNameTable", false));
    }

    // 구조체·패킷 하나. 모양만 보고(키·형식), 타입 이름 풀기와 값 검사는 WireModel 이 한다.
    private static StructDef LoadStruct(Ctx ctx, YamlMappingNode map, bool packet)
    {
        if (packet)
        {
            ctx.Keys(map, "name", "id", "ids", "cs", "doc", "fields");
        }
        else
        {
            ctx.Keys(map, "name", "cs", "doc", "fields", "cppEquality", "cppValidBy");
        }

        var name = ctx.Str(ctx.Req(map, "name"));
        var where = ctx.At(map);
        var csName = ctx.CsTarget(map, name) is { } target ? (target == "true" ? name : target) : null;
        var ids = new List<(string, string)>();
        var template = false;
        if (packet)
        {
            var idNode = ctx.Opt(map, "id");
            var idsNode = ctx.Opt(map, "ids");
            if (idNode is not null && idsNode is not null)
            {
                throw new SchemaException(where, $"{name}: id 와 ids 중 하나만 쓴다");
            }

            if (idsNode is not null)
            {
                ids.AddRange(ctx.Seq(idsNode).Select(node => (ctx.Str(node), ctx.At(node))));
                template = true;
                if (ids.Count < 2)
                {
                    throw new SchemaException(ctx.At(idsNode), $"{name}: ids 는 두 개 이상이다(하나면 id)");
                }
            }
            else
            {
                ids.Add(idNode is null ? (name, where) : (ctx.Str(idNode), ctx.At(idNode)));
            }
        }

        var fields = new List<FieldDef>();
        if (ctx.Opt(map, "fields") is { } fieldsNode)
        {
            foreach (var item in ctx.Seq(fieldsNode))
            {
                var fieldMap = ctx.Map(item);
                ctx.Keys(fieldMap, "name", "type", "doc", "max", "maxName", "maxDoc", "default");
                var typeNode = ctx.Req(fieldMap, "type");
                long? max = ctx.Opt(fieldMap, "max") is { } maxNode ? ctx.Int(maxNode).Value : null;
                fields.Add(new FieldDef(ctx.Str(ctx.Req(fieldMap, "name")), ctx.Str(typeNode).Replace(" ", ""), ctx.OptStr(fieldMap, "doc"),
                    max, ctx.OptStr(fieldMap, "maxName"), ctx.OptStr(fieldMap, "maxDoc"), ctx.OptStr(fieldMap, "default"),
                    ctx.At(fieldMap), ctx.At(typeNode)));
            }
        }

        return new StructDef(name, csName, packet, ids, template, ctx.OptStr(map, "doc"), fields,
            !packet && ctx.OptBool(map, "cppEquality", false), packet ? null : ctx.OptStr(map, "cppValidBy"), where);
    }

    // 데이터 테이블 하나. 모양만 보고(키·형식), 타입·범위·참조 검사는 DataModel 이 한다.
    private static TableDef LoadTable(Ctx ctx, YamlMappingNode map)
    {
        ctx.Keys(map, "name", "csv", "table", "key", "keyDup", "refNoun", "doc", "testDefault", "cpp", "cs", "columns");
        var name = ctx.Str(ctx.Req(map, "name"));
        var where = ctx.At(map);
        (string, string, string?, string)? testDefault = null;
        if (ctx.Opt(map, "testDefault") is { } testNode)
        {
            var testMap = ctx.Map(testNode);
            ctx.Keys(testMap, "name", "text", "doc");
            testDefault = (ctx.Str(ctx.Req(testMap, "name")), ctx.Str(ctx.Req(testMap, "text")), ctx.OptStr(testMap, "doc"), ctx.At(testMap));
        }

        var columns = new List<ColumnDef>();
        foreach (var item in ctx.Seq(ctx.Req(map, "columns")))
        {
            var col = ctx.Map(item);
            ctx.Keys(col, "name", "type", "doc", "cpp", "cs", "min", "max", "minCount", "maxCount", "unique", "label", "names",
                "default", "empty", "optional", "with", "ref", "none");
            var typeNode = ctx.Req(col, "type");
            var (cppOn, cpp) = LangName(ctx, col, "cpp");
            var (csOn, cs) = LangName(ctx, col, "cs");
            columns.Add(new ColumnDef(
                ctx.Str(ctx.Req(col, "name")), ctx.Str(typeNode).Replace(" ", ""), ctx.OptStr(col, "doc"), cppOn, cpp, csOn, cs,
                Located(ctx, col, "min"), Located(ctx, col, "max"), Located(ctx, col, "minCount"), Located(ctx, col, "maxCount"),
                ctx.OptBool(col, "unique", false), ctx.OptStr(col, "label"), ctx.OptStr(col, "names"), ctx.OptStr(col, "default"),
                ctx.OptStr(col, "empty"), ctx.OptBool(col, "optional", false), ctx.OptStr(col, "with"), ctx.OptStr(col, "ref"),
                ctx.OptStr(col, "none"), ctx.At(col), ctx.At(typeNode)));
        }

        return new TableDef(name, ctx.Str(ctx.Req(map, "csv")), ctx.Str(ctx.Req(map, "table")), ctx.OptStr(map, "key"),
            ctx.OptStr(map, "keyDup"), ctx.OptStr(map, "refNoun"), ctx.OptStr(map, "doc"), testDefault,
            LoadTableLang(ctx, map, "cpp"), LoadTableLang(ctx, map, "cs"), columns, where);

        static (bool On, string? Name) LangName(Ctx ctx, YamlMappingNode col, string key) =>
            ctx.OptStr(col, key) switch
            {
                null => (true, null),
                "false" => (false, null),
                "true" => (true, null),
                var text => (true, text),
            };

        static (string, string)? Located(Ctx ctx, YamlMappingNode col, string key) =>
            ctx.Opt(col, key) is { } node ? (ctx.Str(node), ctx.At(node)) : null;
    }

    // 표의 cpp·cs 키: false 면 null(만들지 않는다), 맵이면 row·spec·hooks.
    private static TableLangDef? LoadTableLang(Ctx ctx, YamlMappingNode table, string key)
    {
        var node = ctx.Req(table, key);
        if (node is YamlScalarNode { Value: "false" })
        {
            return null;
        }

        var map = ctx.Map(node);
        ctx.Keys(map, "row", "spec", "hooks");
        string? specType = null;
        string? specKey = null;
        if (ctx.Opt(map, "spec") is { } specNode)
        {
            if (specNode is YamlMappingNode specMap)
            {
                ctx.Keys(specMap, "type", "key");
                specType = ctx.Str(ctx.Req(specMap, "type"));
                specKey = ctx.Str(ctx.Req(specMap, "key"));
            }
            else
            {
                specType = ctx.Str(specNode);
            }
        }

        var hooks = ctx.Opt(map, "hooks") is { } hooksNode ? ctx.Seq(hooksNode).Select(ctx.Str).ToList() : [];
        return new TableLangDef(ctx.Str(ctx.Req(map, "row")), specType, specKey, hooks, ctx.At(map));
    }

    private static List<ValueDef> LoadValues(Ctx ctx, YamlNode node)
    {
        var values = new List<ValueDef>();
        foreach (var item in ctx.Seq(node))
        {
            var map = ctx.Map(item);
            ctx.Keys(map, "name", "value", "doc", "alias", "cs", "payload");
            var (value, hex, digits) = ctx.Int(ctx.Req(map, "value"));
            var payloadNode = ctx.Opt(map, "payload");
            values.Add(new ValueDef(ctx.Str(ctx.Req(map, "name")), value, hex, digits, ctx.OptStr(map, "doc"),
                ctx.OptBool(map, "alias", false), ctx.OptBool(map, "cs", true), ctx.At(map),
                payloadNode is null ? null : ctx.Str(payloadNode), payloadNode is null ? null : ctx.At(payloadNode)));
        }

        return values;
    }

    private static ConstDef LoadConst(Ctx ctx, YamlMappingNode map)
    {
        ctx.Keys(map, "name", "type", "cppType", "value", "expr", "doc", "cs", "cpp");
        var name = ctx.Str(ctx.Req(map, "name"));
        var where = ctx.At(map);
        var type = ctx.Type(ctx.Req(map, "type"));
        var literalNode = ctx.Opt(map, "value");
        var expr = ctx.OptStr(map, "expr");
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
            else if (!double.TryParse(literal, NumberStyles.Float, CultureInfo.InvariantCulture, out var number) || !float.IsFinite((float)number))
            {
                throw new SchemaException(ctx.At(literalNode), $"{name}: float 값이 아니다({literal})");
            }
        }

        string? csClass = null;
        string? csName = null;
        if (ctx.CsTarget(map, name) is { } target)
        {
            var dot = target.IndexOf('.');
            (csClass, csName) = dot < 0 ? (target, name) : (target[..dot], target[(dot + 1)..]);
        }

        return new ConstDef(name, type, ctx.OptStr(map, "cppType"), literal, expr, ctx.OptStr(map, "doc"),
            ctx.OptBool(map, "cpp", true), csClass, csName, where);
    }

    /// <summary>노드 읽기 도우미. 틀리면 파일:줄과 함께 <see cref="SchemaException"/>.</summary>
    private sealed class Ctx(string relPath)
    {
        public string At(YamlNode node) => $"{relPath}:{node.Start.Line}";

        public void Keys(YamlMappingNode map, params string[] allowed)
        {
            foreach (var key in map.Children.Keys)
            {
                var name = Str(key);
                if (!allowed.Contains(name))
                {
                    throw new SchemaException(At(key), $"모르는 키 '{name}'(쓸 수 있는 키: {string.Join(", ", allowed)})");
                }
            }
        }

        public YamlNode? Opt(YamlMappingNode map, string key) =>
            map.Children.TryGetValue(new YamlScalarNode(key), out var node) ? node : null;

        public YamlNode Req(YamlMappingNode map, string key) =>
            Opt(map, key) ?? throw new SchemaException(At(map), $"'{key}' 가 없다");

        public YamlMappingNode Map(YamlNode node) =>
            node as YamlMappingNode ?? throw new SchemaException(At(node), "맵이어야 한다");

        public IEnumerable<YamlNode> Seq(YamlNode node) =>
            (node as YamlSequenceNode ?? throw new SchemaException(At(node), "목록이어야 한다")).Children;

        public string Str(YamlNode node) =>
            (node as YamlScalarNode)?.Value ?? throw new SchemaException(At(node), "값(문자열·숫자)이어야 한다");

        public string? OptStr(YamlMappingNode map, string key) => Opt(map, key) is { } node ? Str(node).TrimEnd() : null;

        public bool OptBool(YamlMappingNode map, string key, bool fallback)
        {
            if (Opt(map, key) is not { } node)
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
            TypeInfo.All.TryGetValue(Str(node), out var type)
                ? type
                : throw new SchemaException(At(node), $"모르는 타입 '{Str(node)}'(쓸 수 있는 것: {string.Join(", ", TypeInfo.All.Keys)})");

        /// <summary>정수 하나. 10진(부호 가능) 또는 0x16진. 16진이면 출력도 같은 자릿수 16진으로 쓴다.</summary>
        public (long Value, bool Hex, int Digits) Int(YamlNode node)
        {
            var text = Str(node);
            if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
                && long.TryParse(text[2..], NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var hex) && text.Length > 2)
            {
                return (hex, true, text.Length - 2);
            }

            if (long.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var value))
            {
                return (value, false, 0);
            }

            throw new SchemaException(At(node), $"정수가 아니다({text})");
        }

        /// <summary>cs 키: 없으면 오류(빠뜨림을 막으려고 명시하게 한다), false 면 null, 아니면 그 문자열.</summary>
        public string? CsTarget(YamlMappingNode map, string name)
        {
            var node = Opt(map, "cs") ?? throw new SchemaException(At(map), $"{name}: 'cs' 가 없다(C# 이름, 만들지 않으면 false)");
            var text = Str(node);
            return text == "false" ? null : text;
        }
    }
}
