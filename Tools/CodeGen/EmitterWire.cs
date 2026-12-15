using System.Globalization;

namespace CodeGen;

// id·구조체·패킷 출력. enum·const 와 같은 출력 파일에 이어서 쓴다(yml 파일 하나 = 출력 하나).
public static partial class Emitter
{
    /// <summary>C# 생성 타입을 담는 손 클래스(Protocol.cs 의 <c>public static partial class Packets</c>).</summary>
    public const string CsContainer = "Packets";

    // ---- C++ ----

    private static void CppWireIncludes(SchemaFile file, Target target, WireModel wire, SortedSet<string> stdIncludes,
        SortedSet<string> quotedIncludes)
    {
        if (file.Ids.Count > 0)
        {
            quotedIncludes.Add("Server/Core/Src/Base/StrongId.h");
        }

        // 태스크 종류 열거형(payload)은 구조체가 없는 파일이어도 본문 구조체 헤더와 Core::PairedTask 가 필요하다.
        if (file.Enums.Any(e => wire.PayloadsOf(e).Any()))
        {
            quotedIncludes.Add("Server/Core/Src/Task/PairedTask.h");
            foreach (var dep in wire.FileDeps[file.OutputName])
            {
                quotedIncludes.Add($"{target.IncludeDir}/{dep}.h");
            }
        }

        var structs = file.AllStructs.Select(wire.Info).ToList();
        if (structs.Count == 0)
        {
            return;
        }

        stdIncludes.Add("cstddef");
        var types = structs.SelectMany(s => s.Fields).Select(f => f.Type).ToList();
        if (types.Any(t => t is StringWire || t is ListWire { Element: StringWire }))
        {
            stdIncludes.Add("string");
        }

        if (types.Any(t => t is ListWire or BytesWire))
        {
            stdIncludes.Add("vector");
        }

        quotedIncludes.Add("Server/Core/Src/Packet/ByteReader.h");
        quotedIncludes.Add("Server/Core/Src/Packet/ByteWriter.h");
        if (file.Packets.Count > 0)
        {
            stdIncludes.Add("span");
            quotedIncludes.Add("Server/Core/Src/Packet/PacketVisit.h");
        }

        if (file.Packets.Count > 0 && wire.Enums.TryGetValue("PacketId", out var packetId)
            && packetId.Output != file.OutputName)
        {
            quotedIncludes.Add($"{target.IncludeDir}/{packetId.Output}.h");
        }

        foreach (var dep in wire.FileDeps[file.OutputName])
        {
            quotedIncludes.Add($"{target.IncludeDir}/{dep}.h");
        }
    }

    private static bool CppWire(Writer w, SchemaFile file, WireModel wire, bool isFirst)
    {
        foreach (var def in file.Ids)
        {
            if (!isFirst)
            {
                w.Line();
            }

            isFirst = false;
            CppComment(w, 1, def.Doc);
            w.Line(1, $"using {def.Name} = Core::StrongId<struct {def.Name}Tag, {def.Type.Cpp}>;");
        }

        foreach (var info in file.AllStructs.Select(wire.Info))
        {
            if (!isFirst)
            {
                w.Line();
            }

            isFirst = false;
            CppStruct(w, info, wire.EmptyStructs.Contains(info.Name));
        }

        if (file.Packets.Count > 0)
        {
            w.Line();
            isFirst = false;
            CppVisit(w, file);
        }

        // 태스크 종류마다 태스크 타입 하나. 구조체 정의 뒤에 둔다(같은 파일 구조체를 본문으로 쓸 수 있게).
        foreach (var def in file.Enums)
        {
            var payloads = wire.PayloadsOf(def).ToList();
            if (payloads.Count == 0)
            {
                continue;
            }

            if (!isFirst)
            {
                w.Line();
            }

            isFirst = false;
            w.Line(1,
                $"// {def.Name} 종류마다 태스크 타입 하나. 본문은 모두 같은 모양 = payload 구조체 New + Prev(Core::PairedTask, 짝은 타입이 강제한다).");
            w.Line(1,
                "// 기록은 UnitOfWork::AddTask<타입>(next, prev), 읽기는 Common::ReadTask<타입>(record). 없던 쪽(추가의 Prev, 삭제의 " +
                "New)은 구조체의 kEmpty.");
            foreach (var (value, payload) in payloads)
            {
                w.Line(1, $"using {value.Name}Task = Core::PairedTask<{payload.Name}, {def.Name}::{value.Name}>;");
            }
        }

        return isFirst;
    }

    // 이 파일 패킷의 id 분기. 손으로 쓴 switch 대신 쓴다: 패킷을 더하면 분기도 같이 늘고, 해석 실패·모르는 id 는 결과로 돌려줘
    // 부른 쪽이 지금처럼 로그를 고른다. visitor 가 받지 않는 패킷은 풀지 않는다(Core::VisitPacketAs).
    private static void CppVisit(Writer w, SchemaFile file)
    {
        w.Line(1,
            $"// {file.RelPath} 패킷 하나를 풀어 visitor(패킷&)로 부른다. visitor 가 받지 않는 패킷·이 파일에 없는 id 는 NotHandled, 풀기 실패는 " +
            $"Malformed.");
        w.Line(1, "template <typename TVisitor>");
        w.Line(1,
            $"[[nodiscard]] Core::EPacketVisit Visit{file.OutputName}Packet(const PacketId id, const std::span<const " +
            $"std::byte> payload, TVisitor&& visitor)");
        w.Line(1, "{");
        w.Line(2, "switch (id)");
        w.Line(2, "{");
        foreach (var def in file.Packets)
        {
            foreach (var (id, _) in def.Ids)
            {
                var type = def.IsTemplate ? id : def.Name;
                w.Line(2, $"case PacketId::{id}: return Core::VisitPacketAs<{type}>(payload, visitor);");
            }
        }

        w.Line(2, "default: return Core::EPacketVisit::NotHandled;");
        w.Line(2, "}");
        w.Line(1, "}");
    }

    private static void CppStruct(Writer w, StructInfo info, bool isEmpty)
    {
        var def = info.Def;
        CppComment(w, 1, def.Doc);
        if (def.IsTemplate)
        {
            w.Line(1, "template <PacketId TPacketId>");
        }

        w.Line(1, $"struct {def.Name}");
        w.Line(1, "{");
        var hasHeader = false;
        if (def.IsPacket)
        {
            w.Line(2,
                def.IsTemplate ? "static constexpr PacketId kPacketId = TPacketId;"
                : $"static constexpr PacketId kPacketId = PacketId::{def.Ids[0].Name};");
            hasHeader = true;
        }

        foreach (var field in info.Fields.Where(f => f.Def.MaxName is not null))
        {
            CppComment(w, 2, field.Def.MaxDoc);
            w.Line(2, $"static constexpr size_t k{field.Def.MaxName} = {field.Def.Max};");
            hasHeader = true;
        }

        if (info.FixedSize is { } size)
        {
            w.Line(2, $"static constexpr size_t kWireBytes = {size};   // 와이어 고정 크기(생성기 계산)");
            hasHeader = true;
        }

        if (isEmpty)
        {
            w.Line(2, "// 빈 값(기본 초기화). 태스크 본문의 없던 쪽(추가의 Prev, 삭제의 New)에 넣는다 -- \"없었다\"도 상태다.");
            w.Line(2, $"static const {def.Name} kEmpty;");
            hasHeader = true;
        }

        if (hasHeader && info.Fields.Count > 0)
        {
            w.Line();
        }

        foreach (var field in info.Fields)
        {
            CppComment(w, 2, field.Def.Doc);
            w.Line(2, $"{CppType(field.Type)} {field.Def.Name}{{{CppDefault(field)}}};");
        }

        if (hasHeader || info.Fields.Count > 0)
        {
            w.Line();
        }

        w.Line(2, $"SERIALIZE_FIELDS({string.Join(", ", info.Fields.Select(f => f.Def.Name))})");
        if (def.HasCppEquality)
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
        if (isEmpty)
        {
            w.Line();
            w.Line(1, $"inline const {def.Name} {def.Name}::kEmpty{{}};");
        }

        if (def.IsTemplate)
        {
            w.Line();
            foreach (var (id, _) in def.Ids)
            {
                w.Line(1, $"using {id} = {def.Name}<PacketId::{id}>;");
            }
        }
    }

    public static string CppType(WireTypeBase type) => type switch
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
        var isFirst = true;
        foreach (var info in structs)
        {
            if (!isFirst)
            {
                w.Line();
            }

            isFirst = false;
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

        if (wire.EmptyStructs.Contains(def.Name))
        {
            w.Line(2, "/// <summary>빈 값(서버 kEmpty 와 같은 기본 초기화). 태스크 본문의 없던 쪽(추가의 Prev, 삭제의 New)이 이 값이다.</summary>");
            w.Line(2, $"public static readonly {name} Empty = new({CsEmptyArgs(info)});");
        }

        w.Line();
        w.Line(2, $"public int GetWireSize() => {CsWireSize(info, wire)};");
        w.Line();
        w.Line(2, "public void Write(ref PacketWriter writer)");
        w.Line(2, "{");
        foreach (var field in info.Fields)
        {
            CsWrite(w, Indent3, field.Type, field.CsName);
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
                w.Line(Indent3, $"var {local} = new {CsArrayNew(list.Element)}[reader.ReadCount()];");
                w.Line(Indent3, $"for (var i = 0; i < {local}.Length; i++)");
                w.Line(Indent3, "{");
                w.Line(Indent4, $"{local}[i] = {CsRead(list.Element)};");
                w.Line(Indent3, "}");
            }
            else
            {
                w.Line(Indent3, $"var {local} = {CsRead(field.Type)};");
            }
        }

        w.Line(Indent3, $"return new({string.Join(", ", locals)});");
        w.Line(2, "}");
        w.Line();
        w.Line(2, $"public byte[] ToBytes() => {CsContainer}.ToBytes(this);");
        w.Line();
        w.Line(2,
            $"public static bool TryRead(ReadOnlySpan<byte> body, out {name} value) => {CsContainer}.TryRead(body, " +
            $"out value);");
        w.Line(1, "}");
    }

    public static string CsType(WireTypeBase type) => type switch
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

    private static string CsEmptyArgs(StructInfo info) => string.Join(", ", info.Fields.Select(CsEmpty));

    // C++ 값 초기화와 같아야 한다: C# default 는 문자열이 null 이고 yml default 를 무시해 C++ kEmpty 와 달라진다.
    private static string CsEmpty(FieldInfo field) => (field.Type, field.Def.Default) switch
    {
        (EnumWire e, { } text) => $"{e.Def.CsName}.{text}",
        (_, { } text) => text,
        (StringWire, _) => "\"\"",
        (BytesWire, _) => "Array.Empty<byte>()",
        (ListWire list, _) => $"Array.Empty<{CsType(list.Element)}>()",
        (StructWire s, _) => $"new {CsContainer}.{s.Info.CsName}({CsEmptyArgs(s.Info)})",
        _ => "default",
    };

    /// <summary>상수 클래스(<see cref="CsConstEnum"/>) 안에 나간다.</summary>
    private static void CsPayloadReaders(Writer w, EnumDef def, WireModel wire)
    {
        foreach (var (value, payload) in wire.PayloadsOf(def)
            .Where(p => p.Value.IsInCs && def.Groups.First(g => g.Values.Contains(p.Value)).IsInCs))
        {
            var type = $"{CsContainer}.{payload.CsName}";
            w.Line();
            w.Line(1,
                $"/// <summary>{value.Name} 본문(<see cref=\"{type}\"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 " +
                $"false.</summary>");
            w.Line(1,
                $"public static bool TryRead{value.Name}({CsContainer}.TaskRecord task, out {type} next, out {type} " +
                $"prev) =>");
            w.Line(2, $"TryReadPaired(task, {value.Name}, out next, out prev);");
        }
    }

    // new T[n] 의 T. 배열 원소가 배열인 경우(목록의 목록)는 검사가 막는다.
    private static string CsArrayNew(WireTypeBase element) => CsType(element);

    private static void CsWrite(Writer w, Int32 indent, WireTypeBase type, string value)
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

    private static string CsWriteOne(WireTypeBase type, string value) => type switch
    {
        PrimWire p => $"writer.Write{p.Method}({value});",
        IdWire id => $"writer.Write{id.Prim.Method}({value});",
        EnumWire e => $"writer.Write{e.Prim.Method}(({e.Prim.Cs}){value});",
        StringWire => $"writer.WriteString({value});",
        BytesWire => $"writer.WriteBytes({value});",
        StructWire => $"{value}.Write(ref writer);",
        _ => throw new InvalidOperationException(type.ToString()),
    };

    private static string CsRead(WireTypeBase type) => type switch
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
                ListWire list when wire.FixedSizeOf(list.Element) is { } elementSize =>
                    $"2 + (({value}?.Length ?? 0) * {elementSize.ToString(CultureInfo.InvariantCulture)})",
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
