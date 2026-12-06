using System.Globalization;
using YamlDotNet.Core;
using YamlDotNet.RepresentationModel;

namespace CodeGen;

/// <summary>yml 이 틀렸다. <see cref="Where"/>는 "Schema/packet.yml:12" 처럼 파일:줄.</summary>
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

public sealed record ValueDef(string Name, long Value, bool Hex, int HexDigits, string? Doc, bool Alias, bool Cs, string Where);

public sealed record GroupDef(string? Name, string? Doc, (long Min, long Max)? Range, bool Cs, List<ValueDef> Values, string Where);

public sealed record EnumDef(
    string Name, string? CsName, bool CsConsts, TypeInfo Type, bool CppGlobalUsing, string? Doc,
    List<(long Value, string Where)> Reserved, List<GroupDef> Groups, string Where)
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

/// <summary>yml 파일 하나. 출력 파일 이름은 <see cref="OutputName"/>(파일 이름을 PascalCase 로: packet.yml → Packet).</summary>
public sealed record SchemaFile(
    string RelPath, string OutputName, List<EnumDef> Enums, List<ConstDef> Consts,
    List<string> CppIncludes, List<CsClassDef> CsClasses);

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
        ctx.Keys(root, "enums", "consts", "cppIncludes", "csClasses");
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
        ctx.Keys(map, "name", "cs", "csConsts", "type", "cppGlobalUsing", "doc", "reserved", "groups", "values");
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
            ctx.OptStr(map, "doc"), reserved, groups, where);
    }

    private static List<ValueDef> LoadValues(Ctx ctx, YamlNode node)
    {
        var values = new List<ValueDef>();
        foreach (var item in ctx.Seq(node))
        {
            var map = ctx.Map(item);
            ctx.Keys(map, "name", "value", "doc", "alias", "cs");
            var (value, hex, digits) = ctx.Int(ctx.Req(map, "value"));
            values.Add(new ValueDef(ctx.Str(ctx.Req(map, "name")), value, hex, digits, ctx.OptStr(map, "doc"),
                ctx.OptBool(map, "alias", false), ctx.OptBool(map, "cs", true), ctx.At(map)));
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
