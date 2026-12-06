using System.Globalization;

namespace CodeGen;

// 2단계(패킷): id·구조체·패킷 출력. 1단계(enum·const)와 같은 파일에 이어서 쓴다(yml 파일 하나 = 출력 하나).
public static partial class Emitter
{
    /// <summary>C# 생성 타입을 담는 손 클래스(Protocol.cs 의 <c>public static partial class Packets</c>).</summary>
    public const string CsContainer = "Packets";

    // ---- C++ ----

    private static void CppWireIncludes(SchemaFile file, Target target, WireModel wire, SortedSet<string> std, SortedSet<string> quoted)
    {
        if (file.Enums.Any(e => e.CppNameTable))
        {
            std.Add("string_view");
        }

        if (file.Ids.Count > 0)
        {
            quoted.Add("Server/Core/Src/Base/StrongId.h");
        }

        var structs = file.AllStructs.Select(wire.Info).ToList();
        if (structs.Count == 0)
        {
            return;
        }

        std.Add("cstddef");
        var types = structs.SelectMany(s => s.Fields).Select(f => f.Type).ToList();
        if (types.Any(t => t is StringWire || t is ListWire { Element: StringWire }))
        {
            std.Add("string");
        }

        if (types.Any(t => t is ListWire or BytesWire))
        {
            std.Add("vector");
        }

        quoted.Add("Server/Core/Src/Packet/ByteReader.h");
        quoted.Add("Server/Core/Src/Packet/ByteWriter.h");
        if (file.Packets.Count > 0 && wire.Enums.TryGetValue("PacketId", out var packetId) && packetId.Output != file.OutputName)
        {
            quoted.Add($"{target.IncludeDir}/{packetId.Output}.h");
        }

        foreach (var dep in wire.FileDeps[file.OutputName])
        {
            quoted.Add($"{target.IncludeDir}/{dep}.h");
        }
    }

    private static void CppNameTable(Writer w, EnumDef def)
    {
        w.Line();
        w.Line(1, $"// {def.Name} → 이름(로그·지표용). 모르는 값은 빈 문자열.");
        w.Line(1, $"[[nodiscard]] constexpr std::string_view {def.Name}Name(const {def.Name} value) noexcept");
        w.Line(1, "{");
        w.Line(2, "switch (value)");
        w.Line(2, "{");
        foreach (var value in def.Values.Where(v => !v.Alias))
        {
            w.Line(2, $"case {def.Name}::{value.Name}: return \"{value.Name}\";");
        }

        w.Line(2, "}");
        w.Line(2, "return {};");
        w.Line(1, "}");
    }

    private static bool CppWire(Writer w, SchemaFile file, WireModel wire, bool first)
    {
        foreach (var def in file.Ids)
        {
            if (!first)
            {
                w.Line();
            }

            first = false;
            CppComment(w, 1, def.Doc);
            w.Line(1, $"using {def.Name} = Core::StrongId<struct {def.Name}Tag, {def.Type.Cpp}>;");
        }

        foreach (var info in file.AllStructs.Select(wire.Info))
        {
            if (!first)
            {
                w.Line();
            }

            first = false;
            CppStruct(w, info);
        }

        return first;
    }

    private static void CppStruct(Writer w, StructInfo info)
    {
        var def = info.Def;
        CppComment(w, 1, def.Doc);
        if (def.Template)
        {
            w.Line(1, "template <PacketId TPacketId>");
        }

        w.Line(1, $"struct {def.Name}");
        w.Line(1, "{");
        var head = false;
        if (def.IsPacket)
        {
            w.Line(2, def.Template ? "static constexpr PacketId kPacketId = TPacketId;" : $"static constexpr PacketId kPacketId = PacketId::{def.Ids[0].Name};");
            head = true;
        }

        foreach (var field in info.Fields.Where(f => f.Def.MaxName is not null))
        {
            CppComment(w, 2, field.Def.MaxDoc);
            w.Line(2, $"static constexpr size_t k{field.Def.MaxName} = {field.Def.Max};");
            head = true;
        }

        if (info.FixedSize is { } size)
        {
            w.Line(2, $"static constexpr size_t kWireBytes = {size};   // 와이어 고정 크기(생성기 계산)");
            head = true;
        }

        if (head && info.Fields.Count > 0)
        {
            w.Line();
        }

        foreach (var field in info.Fields)
        {
            CppComment(w, 2, field.Def.Doc);
            w.Line(2, $"{CppType(field.Type)} {field.Def.Name}{{{CppDefault(field)}}};");
        }

        if (head || info.Fields.Count > 0)
        {
            w.Line();
        }

        w.Line(2, $"SERIALIZE_FIELDS({string.Join(", ", info.Fields.Select(f => f.Def.Name))})");
        if (def.CppEquality)
        {
            w.Line();
            w.Line(2, $"[[nodiscard]] constexpr bool operator==(const {def.Name}&) const noexcept = default;");
        }

        if (def.CppValidBy is { } validBy)
        {
            w.Line();
            w.Line(2, $"// 기본 생성 = \"값 없음\"({validBy} 가 0).");
            w.Line(2, $"[[nodiscard]] bool IsValid() const noexcept {{ return {validBy}.IsValid(); }}");
        }

        w.Line(1, "};");
        if (def.Template)
        {
            w.Line();
            foreach (var (id, _) in def.Ids)
            {
                w.Line(1, $"using {id} = {def.Name}<PacketId::{id}>;");
            }
        }
    }

    public static string CppType(WireType type) => type switch
    {
        PrimWire p => p.Cpp,
        StringWire => "std::string",
        BytesWire => "std::vector<std::byte>",
        IdWire id => id.Def.Name,
        EnumWire e => e.Def.Name,
        StructWire s => s.Info.Name,
        ListWire list => $"std::vector<{CppType(list.Element)}>",
        _ => throw new InvalidOperationException(type.ToString()),
    };

    private static string CppDefault(FieldInfo field) => field.Def.Default switch
    {
        null => "",
        var text when field.Type is EnumWire e => $"{e.Def.Name}::{text}",
        var text => text,
    };

    // ---- C# ----

    private static bool CsWire(Writer w, SchemaFile file, WireModel wire)
    {
        var structs = file.AllStructs.Where(s => s.CsName is not null).Select(wire.Info).ToList();
        if (structs.Count == 0)
        {
            return false;
        }

        w.Line();
        w.Line($"public static partial class {CsContainer}");
        w.Line("{");
        var first = true;
        foreach (var info in structs)
        {
            if (!first)
            {
                w.Line();
            }

            first = false;
            CsStruct(w, info, wire);
        }

        w.Line("}");
        return true;
    }

    private static void CsStruct(Writer w, StructInfo info, WireModel wire)
    {
        var def = info.Def;
        var name = info.CsName!;
        var docLines = DocLines(def.Doc).Select(EscapeXml).ToList();
        if (docLines.Count > 0)
        {
            CsDoc(w, 1, def.Doc);
        }

        foreach (var field in info.Fields.Where(f => f.Def.Doc is not null))
        {
            var lines = DocLines(field.Def.Doc).Select(EscapeXml).ToList();
            w.Line(1, $"/// <param name=\"{field.CsName}\">{string.Join(" ", lines.Where(l => l.Length > 0))}</param>");
        }

        var parameters = string.Join(", ", info.Fields.Select(f => $"{CsType(f.Type)} {f.CsName}"));
        w.Line(1, $"public readonly partial record struct {name}({parameters}) : IPacketData<{name}>");
        w.Line(1, "{");
        if (def.IsPacket)
        {
            w.Line(2, $"public const PacketId Id = PacketId.{def.Ids[0].Name};");
        }

        foreach (var field in info.Fields.Where(f => f.Def.MaxName is not null))
        {
            CsDoc(w, 2, field.Def.MaxDoc);
            w.Line(2, $"public const int {field.Def.MaxName} = {field.Def.Max};");
        }

        if (info.FixedSize is { } size)
        {
            w.Line(2, $"/// <summary>와이어 고정 크기(생성기 계산).</summary>");
            w.Line(2, $"public const int WireSize = {size};");
        }

        w.Line();
        w.Line(2, $"public int GetWireSize() => {CsWireSize(info, wire)};");
        w.Line();
        w.Line(2, "public void Write(ref PacketWriter writer)");
        w.Line(2, "{");
        foreach (var field in info.Fields)
        {
            CsWrite(w, 3, field.Type, field.CsName);
        }

        w.Line(2, "}");
        w.Line();
        w.Line(2, $"public static {name} Read(ref PacketReader reader)");
        w.Line(2, "{");
        var locals = new List<string>();
        foreach (var (field, index) in info.Fields.Select((f, i) => (f, i)))
        {
            var local = $"v{index}";
            locals.Add(local);
            if (field.Type is ListWire list)
            {
                w.Line(3, $"var {local} = new {CsArrayNew(list.Element)}[reader.ReadCount()];");
                w.Line(3, $"for (var i = 0; i < {local}.Length; i++)");
                w.Line(3, "{");
                w.Line(4, $"{local}[i] = {CsRead(list.Element)};");
                w.Line(3, "}");
            }
            else
            {
                w.Line(3, $"var {local} = {CsRead(field.Type)};");
            }
        }

        w.Line(3, $"return new({string.Join(", ", locals)});");
        w.Line(2, "}");
        w.Line();
        w.Line(2, $"public byte[] ToBytes() => {CsContainer}.ToBytes(this);");
        w.Line();
        w.Line(2, $"public static bool TryRead(ReadOnlySpan<byte> body, out {name} value) => {CsContainer}.TryRead(body, out value);");
        w.Line(1, "}");
    }

    public static string CsType(WireType type) => type switch
    {
        PrimWire p => p.Cs,
        StringWire => "string",
        BytesWire => "byte[]",
        IdWire id => id.Prim.Cs,
        EnumWire e => e.Def.CsName!,
        StructWire s => $"{CsContainer}.{s.Info.CsName}",
        ListWire list => CsType(list.Element) + "[]",
        _ => throw new InvalidOperationException(type.ToString()),
    };

    // new T[n] 의 T. 배열 원소가 배열인 경우(목록의 목록)는 검사가 막는다.
    private static string CsArrayNew(WireType element) => CsType(element);

    private static void CsWrite(Writer w, int indent, WireType type, string value)
    {
        switch (type)
        {
            case ListWire list:
                w.Line(indent, $"writer.WriteCount({value}?.Length ?? 0);");
                w.Line(indent, $"foreach (var item in {value} ?? Array.Empty<{CsType(list.Element)}>())");
                w.Line(indent, "{");
                CsWrite(w, indent + 1, list.Element, "item");
                w.Line(indent, "}");
                break;
            default:
                w.Line(indent, CsWriteOne(type, value));
                break;
        }
    }

    private static string CsWriteOne(WireType type, string value) => type switch
    {
        PrimWire p => $"writer.Write{p.Method}({value});",
        IdWire id => $"writer.Write{id.Prim.Method}({value});",
        EnumWire e => $"writer.Write{e.Prim.Method}(({e.Prim.Cs}){value});",
        StringWire => $"writer.WriteString({value});",
        BytesWire => $"writer.WriteBytes({value});",
        StructWire => $"{value}.Write(ref writer);",
        _ => throw new InvalidOperationException(type.ToString()),
    };

    private static string CsRead(WireType type) => type switch
    {
        PrimWire p => $"reader.Read{p.Method}()",
        IdWire id => $"reader.Read{id.Prim.Method}()",
        EnumWire e => $"({e.Def.CsName})reader.Read{e.Prim.Method}()",
        StringWire => "reader.ReadString()",
        BytesWire => "reader.ReadBytes()",
        StructWire s => $"{CsContainer}.{s.Info.CsName}.Read(ref reader)",
        _ => throw new InvalidOperationException(type.ToString()),
    };

    // 고정 부분은 생성기가 더한 상수 하나, 가변 부분만 식으로.
    private static string CsWireSize(StructInfo info, WireModel wire)
    {
        if (info.FixedSize is not null)
        {
            return "WireSize";
        }

        var constant = 0;
        var parts = new List<string>();
        foreach (var field in info.Fields)
        {
            if (wire.FixedSizeOf(field.Type) is { } size)
            {
                constant += size;
                continue;
            }

            var value = field.CsName;
            parts.Add(field.Type switch
            {
                StringWire => $"PacketWriter.SizeOf({value})",
                BytesWire => $"2 + ({value}?.Length ?? 0)",
                StructWire => $"{value}.GetWireSize()",
                ListWire list when wire.FixedSizeOf(list.Element) is { } elementSize => $"2 + (({value}?.Length ?? 0) * {elementSize.ToString(CultureInfo.InvariantCulture)})",
                ListWire => $"PacketWriter.SizeOf({value})",
                _ => throw new InvalidOperationException(field.Type.ToString()),
            });
        }

        if (constant > 0)
        {
            parts.Insert(0, constant.ToString(CultureInfo.InvariantCulture));
        }

        return string.Join(" + ", parts);
    }
}
