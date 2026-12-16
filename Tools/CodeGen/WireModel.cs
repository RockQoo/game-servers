namespace CodeGen;

/// <summary>바이트 형식은 서버 <c>Core/Src/Packet/ByteTraits.h</c> 맨 위와 같아야 한다(리틀 엔디안, 길이·개수 uint16).</summary>
public abstract record WireTypeBase;

/// <summary><see cref="Method"/>은 C# PacketWriter/Reader 의 Write·Read 뒤 이름(Int64 → WriteInt64).</summary>
public sealed record PrimWire(string Name, string Cpp, string Cs, Int32 Size, string Method, bool IsSigned,
    bool IsFloat,
    bool IsBool) : WireTypeBase
{
    public const Int32 BitsPerByte = 8;

    public bool IsInteger => !IsFloat && !IsBool;

    public Int64 Min => IsInteger ? (IsSigned ? -(1L << (Size * BitsPerByte - 1)) : 0) : 0;

    // uint64 의 위쪽 반은 long 으로 못 담는다. 기본값·샘플 범위 검사에만 쓰고 그 값까지 갈 일이 없다.
    public Int64 Max =>
        IsInteger ? (Size == sizeof(Int64) ? Int64.MaxValue
            : IsSigned ? (1L << (Size * BitsPerByte - 1)) - 1 : (1L << (Size * BitsPerByte)) - 1) : 0;

    public static readonly IReadOnlyDictionary<string, PrimWire> AllPrims = new Dictionary<string, PrimWire>
    {
        ["int8"] = new("int8", "int8_t", "sbyte", sizeof(SByte), "SByte", true, false, false),
        ["uint8"] = new("uint8", "uint8_t", "byte", sizeof(Byte), "Byte", false, false, false),
        ["int16"] = new("int16", "int16_t", "short", sizeof(Int16), "Int16", true, false, false),
        ["uint16"] = new("uint16", "uint16_t", "ushort", sizeof(UInt16), "UInt16", false, false, false),
        ["int32"] = new("int32", "int32_t", "int", sizeof(Int32), "Int32", true, false, false),
        ["uint32"] = new("uint32", "uint32_t", "uint", sizeof(UInt32), "UInt32", false, false, false),
        ["int64"] = new("int64", "int64_t", "long", sizeof(Int64), "Int64", true, false, false),
        ["uint64"] = new("uint64", "uint64_t", "ulong", sizeof(UInt64), "UInt64", false, false, false),
        ["float"] = new("float", "float", "float", sizeof(Single), "Single", true, true, false),
        ["bool"] = new("bool", "bool", "bool", sizeof(Boolean), "Bool", false, false, true),
    };
}

/// <summary>길이(uint16) + UTF-8 바이트. C++ std::string 은 받은 바이트 그대로다(UTF-8 검사는 핸들러).</summary>
public sealed record StringWire : WireTypeBase;

/// <summary>해석하지 않는 바이트: 개수(uint16) + 바이트. C++ <c>std::vector&lt;std::byte&gt;</c>, C# <c>byte[]</c>.</summary>
public sealed record BytesWire : WireTypeBase;

/// <summary>StrongId. 와이어는 감싼 값 그대로.</summary>
public sealed record IdWire(IdDef Def, PrimWire Prim, string Output) : WireTypeBase;

public sealed record EnumWire(EnumDef Def, PrimWire Prim, string Output) : WireTypeBase;

public sealed record StructWire(StructInfo Info) : WireTypeBase;

/// <summary>개수(uint16) + 원소.</summary>
public sealed record ListWire(WireTypeBase Element) : WireTypeBase;

public sealed record FieldInfo(FieldDef Def, WireTypeBase Type)
{
    public string CsName => char.ToUpperInvariant(Def.Name[0]) + Def.Name[1..];
}

/// <summary><see cref="FixedSize"/>는 값과 무관하게 같은 바이트 수, 가변이면 null.</summary>
public sealed class StructInfo(StructDef def, string output, string relPath)
{
    public StructDef Def { get; } = def;
    public string Output { get; } = output;
    public string RelPath { get; } = relPath;
    public List<FieldInfo> Fields { get; } = [];
    public Int32? FixedSize { get; set; }

    /// <summary>가장 긴 바이트 수. 문자열·바이트·상한 없는 목록이 있으면 null.</summary>
    public Int64? MaxSize { get; set; }

    public string Name => Def.Name;
    public string? CsName => Def.CsName;
}

/// <summary>
/// 구조체·패킷·id 를 풀고 검사한다(<see cref="Validator.Validate"/>가 enum·const 검사 뒤 부른다). 검사는 실제로 깨지는 것 위주다.
/// </summary>
public sealed partial class WireModel
{
    /// <summary>limit.yml 상수. 대역 이름이 C2 로 시작하는 PacketId 를 쓰는 패킷의 예산이다.</summary>
    public const string ClientSendLimitName = "MaxClientSendBodyBytes";

    /// <summary>limit.yml 상수. 그 밖의 패킷의 예산이다.</summary>
    public const string FrameLimitName = "MaxFrameBodyBytes";

    // 목록 필드 타입 "list<항목 타입>" 의 앞부분
    private const string ListPrefix = "list<";

    /// <summary>
    /// 위 상수가 읽은 yml 에 없을 때 쓰는 값(검사기 시험 사례처럼 limit.yml 없이 yml 하나만 돌릴 때). 실제 생성은 limit.yml 값을 쓴다.
    /// 서버 설정(packet.max_client_body_bytes·packet.max_body_bytes)의 최소가 그 상수라, 여기서 통과한 패킷은 어느 설정에서도 끊기지 않는다.
    /// </summary>
    public const Int64 DefaultClientSendBodyBytes = 65536;

    public const Int64 DefaultFrameBodyBytes = 1048576;

    /// <summary>가장 큰 봉투(사람 단위 봉투 playerId 8 + 세션 8 + 안쪽 id 2). 상한 계산은 이만큼 뺀 예산으로 본다.</summary>
    public const Int32 MaxEnvelopeBytes = 18;

    // C# 생성 타입이 쓰는 멤버 이름(필드 속성 이름과 겹치면 안 된다). C++ 은 SERIALIZE_FIELDS 가 만드는 것 + 생성 멤버.
    private static readonly HashSet<string> s_csReservedMembers =
        ["Id", "WireSize", "GetWireSize", "Write", "Read", "ToBytes", "TryRead", "Empty"];
    private static readonly HashSet<string> s_cppReservedMembers =
        ["Write", "Read", "IsBlittableLayout", "kPacketId", "kWireBytes", "IsValid", "kEmpty"];

    public Dictionary<string, StructInfo> Structs { get; } = new(StringComparer.Ordinal);
    public Dictionary<string, (IdDef Def, string Output)> Ids { get; } = new(StringComparer.Ordinal);
    public Dictionary<string, (EnumDef Def, string Output)> Enums { get; } = new(StringComparer.Ordinal);

    /// <summary>yml 파일(출력 이름) → 그 파일이 쓰는 다른 파일(출력 이름). C++ include 를 만든다.</summary>
    public Dictionary<string, SortedSet<string>> FileDeps { get; } = new(StringComparer.Ordinal);

    /// <summary>태스크 종류(열거자) → task.yml 의 <c>payload</c> 구조체. 본문은 그 구조체 New + Prev 두 개다.</summary>
    public Dictionary<ValueDef, StructInfo> Payloads { get; } = new(ReferenceEqualityComparer.Instance);

    /// <summary>
    /// 빈 값 상수(C++ <c>kEmpty</c>, C# <c>Empty</c>)를 만드는 구조체 이름: 태스크 본문으로 쓰이고 <c>IsValid</c>(cppValidBy)가 있는 것.
    /// IsValid 가 없는 구조체(레벨·재화)는 기본값이 정상 상태라 "없었다"와 가를 수 없으므로 빈 값을 만들지 않는다.
    /// </summary>
    public HashSet<string> EmptyStructs { get; } = new(StringComparer.Ordinal);

    public StructInfo Info(StructDef def) => Structs[def.Name];

    /// <summary>열거자 중 payload 가 있는 것(태스크 종류 열거형이 아니면 빈 목록).</summary>
    public IEnumerable<(ValueDef Value, StructInfo Payload)> PayloadsOf(EnumDef def) =>
        def.Values.Where(Payloads.ContainsKey).Select(value => (value, Payloads[value]));

    public delegate void Failer(string where, string message);

    public delegate void IdentChecker(string name, string where, string what, bool isInCpp, bool isInCs);

    public delegate void DocChecker(string? doc, string where, string what);

    /// <param name="claimCpp">C++ Common 이름공간에 이름 하나를 넣는다(겹치면 그쪽이 오류를 남긴다).</param>
    /// <param name="csTopTypes">C# GameClient.Net 바로 아래 타입 이름(열거형, 상수 클래스). Packets 안 타입이 이 이름을 가리면 손 코드가 깨진다.</param>
    /// <param name="csConstNames">C# "클래스.이름" 상수. Packets 안 타입 이름이 Packets 상수와 겹치면 안 된다.</param>
    /// <param name="constValues">정수 상수 값(중립 이름 → 값). 패킷 예산
    /// 상수(<see cref="ClientSendLimitName"/>·<see cref="FrameLimitName"/>)를 여기서 읽는다.</param>
    public static WireModel Build(IReadOnlyList<SchemaFile> files, Failer fail, IdentChecker checkIdent,
                                  DocChecker checkDoc,
                                  Action<string, string> claimCpp, IReadOnlyDictionary<string, string> csTopTypes,
                                  IReadOnlyDictionary<string, string> csConstNames,
                                  IReadOnlyDictionary<string, Int64> constValues)
    {
        var model = new WireModel();
        foreach (var file in files)
        {
            model.FileDeps[file.OutputName] = new SortedSet<string>(StringComparer.Ordinal);
            foreach (var def in file.Enums)
            {
                model.Enums.TryAdd(def.Name, (def, file.OutputName));
            }
        }

        foreach (var file in files)
        {
            foreach (var def in file.Ids)
            {
                checkIdent(def.Name, def.Where, "id", true, false);
                checkDoc(def.Doc, def.Where, def.Name);
                claimCpp(def.Name, def.Where);
                model.Ids.TryAdd(def.Name, (def, file.OutputName));
            }
        }

        var packetId = model.Enums.TryGetValue("PacketId", out var found) ? found.Def : null;

        // 정의 순서대로 넣는다. 필드가 가리키는 구조체는 그때 이미 있어야 한다(같은 파일은 앞에, 다른 파일은 순환만 아니면 된다 -- 다른 파일은
        // 이름만 먼저 다 모아 두고 필드를 푼다).
        foreach (var file in files)
        {
            foreach (var def in file.AllStructs)
            {
                if (!model.Structs.TryAdd(def.Name, new StructInfo(def, file.OutputName, file.RelPath)))
                {
                    fail(def.Where, $"구조체 이름 '{def.Name}' 이 겹친다(처음: {model.Structs[def.Name].Def.Where})");
                }
            }
        }

        model.ResolveStructs(files, packetId, fail, checkIdent, checkDoc, claimCpp, csTopTypes, csConstNames);
        model.ResolvePayloads(files, fail, claimCpp, csConstNames);
        model.CheckCycles(files, fail);
        foreach (var info in model.Structs.Values)
        {
            model.Size(info, []);
        }

        model.CheckPacketBudgets(packetId, constValues, fail);
        return model;
    }

    private void ResolveStructs(IReadOnlyList<SchemaFile> files, EnumDef? packetId, Failer fail,
                                IdentChecker checkIdent, DocChecker checkDoc, Action<string, string> claimCpp,
                                IReadOnlyDictionary<string, string> csTopTypes,
                                IReadOnlyDictionary<string, string> csConstNames)
    {
        var usedIds = new Dictionary<string, string>(StringComparer.Ordinal);
        var csNestedNames = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var file in files)
        {
            var seenNames = new HashSet<string>(StringComparer.Ordinal);
            foreach (var def in file.AllStructs)
            {
                var info = Structs[def.Name];
                if (!ReferenceEquals(info.Def, def))
                {
                    // 이름이 겹친 뒤 것(위에서 오류)
                    continue;
                }

                var what = def.IsPacket ? "패킷" : "구조체";
                checkIdent(def.Name, def.Where, what, true, false);
                checkDoc(def.Doc, def.Where, def.Name);
                claimCpp(def.Name, def.Where);
                if (def.CsName is { } csName)
                {
                    checkIdent(csName, def.Where, "C# 이름", false, true);
                    if (csName == "Packets")
                    {
                        fail(def.Where, $"{def.Name}: C# 이름 'Packets' 는 생성 타입을 담는 클래스 이름이다");
                    }
                    else if (csTopTypes.TryGetValue(csName, out var topAt))
                    {
                        fail(def.Where,
                            $"{def.Name}: C# 이름 '{csName}' 이 바깥 타입({topAt})을 가린다(Packets 안 손 코드가 그 이름으로 엉뚱한 타입을 본다)");
                    }
                    else if (csConstNames.TryGetValue($"Packets.{csName}", out var constAt))
                    {
                        fail(def.Where, $"{def.Name}: C# 이름 'Packets.{csName}' 이 상수와 겹친다({constAt})");
                    }
                    else if (!csNestedNames.TryAdd(csName, def.Where))
                    {
                        fail(def.Where, $"{def.Name}: C# 이름 'Packets.{csName}' 이 겹친다(처음: {csNestedNames[csName]})");
                    }
                }

                if (def.IsPacket)
                {
                    CheckPacketIds(def, packetId, usedIds, fail, claimCpp);
                }

                ResolveFields(file, info, seenNames, fail, checkIdent, checkDoc);
                seenNames.Add(def.Name);
            }
        }
    }

    private void CheckPacketBudgets(EnumDef? packetId, IReadOnlyDictionary<string, Int64> constValues, Failer fail)
    {
        // 봉투는 가장 큰 것을 뺀다: 중계 홉이 다시 씌우는 봉투 안에도 들어가야 한다. 클라이언트가 보내는 패킷은 Gateway 받기 상한이 더 작다.
        // 상한 없는 문자열·바이트·목록이 있으면 계산하지 않는다(보내는 쪽이 예산을 본다, 예: FitSnapshotMails).
        var clientLimit = constValues.TryGetValue(ClientSendLimitName, out var clientValue) ? clientValue
            : DefaultClientSendBodyBytes;
        var frameLimit =
            constValues.TryGetValue(FrameLimitName, out var frameValue) ? frameValue : DefaultFrameBodyBytes;
        foreach (var info in Structs.Values.Where(i => i.Def.IsPacket && i.MaxSize is not null))
        {
            var isFromClient = IsSentByClient(info.Def, packetId);
            var (limit, limitName) = isFromClient ? (clientLimit, ClientSendLimitName) : (frameLimit, FrameLimitName);
            var budget = limit - MaxEnvelopeBytes;
            if (info.MaxSize > budget)
            {
                var who = isFromClient ? "클라이언트가 보내는 " : "";
                fail(info.Def.Where,
                    $"{info.Name}: 상한대로 꽉 채우면 {info.MaxSize}바이트로 {who}프레임 본문 예산 {budget}(= {limitName} {limit} - 봉투 " +
                    $"{MaxEnvelopeBytes})을 넘는다(max 를 줄인다)");
            }
        }
    }

    // 클라이언트가 보내는 패킷인가: 쓰는 PacketId 중 하나라도 대역 이름이 C2 로 시작한다(packet.yml 머리말 "이름 앞 3글자 = 보내는 노드 2 받는 노드").
    private static bool IsSentByClient(StructDef def, EnumDef? packetId) =>
        packetId is not null && def.Ids.Any(pair =>
            packetId.Groups.FirstOrDefault(g => g.Values.Any(v => v.Name == pair.Name))?.Name?.StartsWith("C2",
                StringComparison.Ordinal) == true);

    private static void CheckPacketIds(StructDef def, EnumDef? packetId, Dictionary<string, string> usedIds,
        Failer fail,
                                       Action<string, string> claimCpp)
    {
        if (def.IsTemplate && def.CsName is not null)
        {
            fail(def.Where, $"{def.Name}: ids(여러 id 를 쓰는 템플릿) 패킷은 C# 에 만들지 않는다(cs: false)");
        }

        foreach (var (id, where) in def.Ids)
        {
            if (def.IsTemplate)
            {
                // using <id> = 템플릿<PacketId::id>
                claimCpp(id, where);
            }

            if (packetId is null)
            {
                fail(where, $"{def.Name}: PacketId 열거형이 없다(packet.yml)");
                continue;
            }

            var group = packetId.Groups.FirstOrDefault(g => g.Values.Any(v => v.Name == id));
            var value = group?.Values.First(v => v.Name == id);
            if (value is null)
            {
                fail(where, $"{def.Name}: '{id}' 는 PacketId 열거자가 아니다");
                continue;
            }

            if (!usedIds.TryAdd(id, where))
            {
                fail(where, $"{def.Name}: PacketId.{id} 를 다른 패킷도 쓴다(처음: {usedIds[id]})");
            }

            if (def.CsName is not null && !(packetId.CsName is not null && group!.IsInCs && value.IsInCs))
            {
                fail(where, $"{def.Name}: C# 패킷인데 PacketId.{id} 가 C# 에 없다(그 대역·값의 cs: false)");
            }
        }
    }

    private void Depend(string from, string to)
    {
        if (from != to)
        {
            FileDeps[from].Add(to);
        }
    }

    // 파일끼리 include 가 돌면 C++ 이 깨진다(#pragma once 로 한쪽 정의가 안 보인다).
    private void CheckCycles(IReadOnlyList<SchemaFile> files, Failer fail)
    {
        // 1 = 보는 중, 2 = 끝
        var state = new Dictionary<string, Int32>(StringComparer.Ordinal);
        var stackNames = new List<string>();
        foreach (var file in files)
        {
            if (Visit(file.OutputName))
            {
                return;
            }
        }

        bool Visit(string name)
        {
            if (state.GetValueOrDefault(name) == 2)
            {
                return false;
            }

            if (state.GetValueOrDefault(name) == 1)
            {
                var cycleNames = stackNames.SkipWhile(n => n != name).Append(name);
                var rel = files.First(f => f.OutputName == name).RelPath;
                fail(rel, $"파일끼리 타입 참조가 돈다({string.Join(" -> ", cycleNames)}). 같이 쓰는 구조체를 한 파일로 옮긴다");
                return true;
            }

            state[name] = 1;
            stackNames.Add(name);
            foreach (var dep in FileDeps.GetValueOrDefault(name) ?? [])
            {
                if (Visit(dep))
                {
                    return true;
                }
            }

            stackNames.RemoveAt(stackNames.Count - 1);
            state[name] = 2;
            return false;
        }
    }

    // 고정 크기·가장 긴 크기. 정의 순서가 검사된 뒤라 순환이 없지만 오류가 남은 모델에서도 끝나게 지나간 것을 기억한다.
    private void Size(StructInfo info, HashSet<string> visitingNames)
    {
        if (info.FixedSize is not null || info.MaxSize is not null || !visitingNames.Add(info.Name))
        {
            return;
        }

        Int32? fixedSize = 0;
        Int64? maxSize = 0;
        foreach (var field in info.Fields)
        {
            var (fieldFixed, fieldMax) = SizeOf(field.Type, field.Def.Max, visitingNames);
            fixedSize = fixedSize is { } a && fieldFixed is { } b ? a + b : null;
            maxSize = maxSize is { } c && fieldMax is { } d ? c + d : null;
        }

        info.FixedSize = fixedSize;
        info.MaxSize = maxSize;
    }

    public (Int32? Fixed, Int64? Max) SizeOf(WireTypeBase type, Int64? max, HashSet<string> visitingNames)
    {
        switch (type)
        {
            case PrimWire p:
                return (p.Size, p.Size);
            case IdWire id:
                return (id.Prim.Size, id.Prim.Size);
            case EnumWire e:
                return (e.Prim.Size, e.Prim.Size);
            case StructWire s:
                Size(s.Info, visitingNames);
                return (s.Info.FixedSize, s.Info.MaxSize ?? (Int64?)s.Info.FixedSize);
            case ListWire list:
                var (_, elementMax) = SizeOf(list.Element, null, visitingNames);
                return (null, max is { } m && elementMax is { } e2 ? 2 + (m * e2) : null);
            case StringWire:
                // 길이(uint16) + 상한 바이트. 상한이 없으면 계산하지 않는다
                return (null, max is { } bytes ? 2 + bytes : null);
            default:
                // 바이트
                return (null, null);
        }
    }

    /// <summary>원소 하나의 고정 크기(C# 목록 크기 계산이 곱셈으로 끝나는가).</summary>
    public Int32? FixedSizeOf(WireTypeBase type) => SizeOf(type, null, []).Fixed;
}
