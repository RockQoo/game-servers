namespace CodeGen;

/// <summary>필드 타입 하나를 푼 것. 바이트 형식은 서버 <c>Core/Src/Packet/ByteTraits.h</c> 맨 위와 같다(리틀 엔디안, 길이·개수 uint16).</summary>
public abstract record WireType;

/// <summary>정수·float·bool. <see cref="Method"/>은 C# PacketWriter/Reader 의 Write·Read 뒤 이름(Int64 → WriteInt64).</summary>
public sealed record PrimWire(string Name, string Cpp, string Cs, int Size, string Method, bool Signed, bool IsFloat, bool IsBool) : WireType
{
    public bool IsInteger => !IsFloat && !IsBool;

    public long Min => IsInteger ? (Signed ? -(1L << (Size * 8 - 1)) : 0) : 0;

    // uint64 의 위쪽 반은 long 으로 못 담는다. 기본값·샘플 범위 검사에만 쓰고 그 값까지 갈 일이 없다.
    public long Max => IsInteger ? (Size == 8 ? long.MaxValue : Signed ? (1L << (Size * 8 - 1)) - 1 : (1L << (Size * 8)) - 1) : 0;

    public static readonly IReadOnlyDictionary<string, PrimWire> All = new Dictionary<string, PrimWire>
    {
        ["int8"] = new("int8", "int8_t", "sbyte", 1, "SByte", true, false, false),
        ["uint8"] = new("uint8", "uint8_t", "byte", 1, "Byte", false, false, false),
        ["int16"] = new("int16", "int16_t", "short", 2, "Int16", true, false, false),
        ["uint16"] = new("uint16", "uint16_t", "ushort", 2, "UInt16", false, false, false),
        ["int32"] = new("int32", "int32_t", "int", 4, "Int32", true, false, false),
        ["uint32"] = new("uint32", "uint32_t", "uint", 4, "UInt32", false, false, false),
        ["int64"] = new("int64", "int64_t", "long", 8, "Int64", true, false, false),
        ["uint64"] = new("uint64", "uint64_t", "ulong", 8, "UInt64", false, false, false),
        ["float"] = new("float", "float", "float", 4, "Single", true, true, false),
        ["bool"] = new("bool", "bool", "bool", 1, "Bool", false, false, true),
    };
}

/// <summary>길이(uint16) + UTF-8 바이트. C++ std::string 은 받은 바이트 그대로(검사는 핸들러), C# string.</summary>
public sealed record StringWire : WireType;

/// <summary>해석하지 않는 바이트: 개수(uint16) + 바이트. C++ <c>std::vector&lt;std::byte&gt;</c>, C# <c>byte[]</c>.</summary>
public sealed record BytesWire : WireType;

/// <summary>StrongId. 와이어는 감싼 값 그대로.</summary>
public sealed record IdWire(IdDef Def, PrimWire Prim, string Output) : WireType;

public sealed record EnumWire(EnumDef Def, PrimWire Prim, string Output) : WireType;

public sealed record StructWire(StructInfo Info) : WireType;

/// <summary>개수(uint16) + 원소.</summary>
public sealed record ListWire(WireType Element) : WireType;

public sealed record FieldInfo(FieldDef Def, WireType Type)
{
    /// <summary>C# 속성 이름(camel → Pascal).</summary>
    public string CsName => char.ToUpperInvariant(Def.Name[0]) + Def.Name[1..];
}

/// <summary>구조체·패킷 하나를 푼 것. 크기는 생성기가 계산한다(<see cref="FixedSize"/>: 값과 무관하게 같은 바이트 수, 가변이면 null).</summary>
public sealed class StructInfo(StructDef def, string output, string relPath)
{
    public StructDef Def { get; } = def;
    public string Output { get; } = output;
    public string RelPath { get; } = relPath;
    public List<FieldInfo> Fields { get; } = [];
    public int? FixedSize { get; set; }

    /// <summary>가장 긴 바이트 수. 문자열·바이트·상한 없는 목록이 있으면 null.</summary>
    public long? MaxSize { get; set; }

    public string Name => Def.Name;
    public string? CsName => Def.CsName;
}

/// <summary>
/// 구조체·패킷·id 를 풀고 검사한다(<see cref="Validator.Validate"/>가 enum·const 검사 뒤 부른다). 검사는 실제로 깨지는 것 위주다:
/// <list type="bullet">
/// <item>이름: 식별자·예약어, 언어마다 한 이름공간 안 중복(C++ Common, C# Packets 안 + 바깥 타입 이름 가림), 필드 이름 중복, 생성 멤버와 겹침</item>
/// <item>패킷 id: PacketId 열거자인가, 한 id 를 두 패킷이 쓰는가, C# 패킷인데 그 id 가 C# 에 없는가</item>
/// <item>타입: 모르는 타입, 뒤에 정의된 구조체(같은 파일), 파일끼리 순환, C# 패킷이 C# 에 없는 타입을 쓰는가, 목록의 목록·bool 목록·크기 0 원소</item>
/// <item>크기: 목록 상한(1~65535, 개수가 uint16), 상한으로 정해지는 가장 긴 본문이 프레임 본문 상한(봉투 뺀 값)을 넘는가
/// -- 클라이언트가 보내는 패킷(PacketId 대역 이름이 C2 로 시작)은 <see cref="ClientSendLimitName"/>, 나머지는 <see cref="FrameLimitName"/></item>
/// <item>태스크 본문(task.yml 열거자의 payload): 모르는 구조체, 값 0(None) 말고 빠짐, None 에 있음, 밑 타입 uint16, C# 은 csConsts 와 C# 구조체</item>
/// </list>
/// </summary>
public sealed class WireModel
{
    /// <summary>
    /// 클라이언트가 보내는 본문 상한 상수 이름(limit.yml, C++ <c>Common::kMaxClientSendBodyBytes</c>, C# <c>Packets.MaxClientSendBodyBytes</c>).
    /// 대역 이름이 C2 로 시작하는 PacketId(패킷 이름 앞 3글자 = 보내는 노드 2 받는 노드)를 쓰는 패킷의 예산이다.
    /// </summary>
    public const string ClientSendLimitName = "MaxClientSendBodyBytes";

    /// <summary>그 밖의 프레임 본문 상한 상수 이름(limit.yml, C++ <c>Common::kMaxFrameBodyBytes</c>, C# <c>Packets.MaxFrameBodyBytes</c>).</summary>
    public const string FrameLimitName = "MaxFrameBodyBytes";

    /// <summary>
    /// 위 상수가 읽은 yml 에 없을 때 쓰는 값(검사기 시험 사례처럼 limit.yml 없이 yml 하나만 돌릴 때). 실제 생성은 limit.yml 값을 쓴다.
    /// 서버 설정(packet.max_client_body_bytes·packet.max_body_bytes)의 최소가 그 상수라, 여기서 통과한 패킷은 어느 설정에서도 끊기지 않는다.
    /// </summary>
    public const long DefaultClientSendBodyBytes = 65536;

    public const long DefaultFrameBodyBytes = 1048576;

    /// <summary>가장 큰 봉투(사람 단위 봉투 playerId 8 + 세션 8 + 안쪽 id 2). 상한 계산은 이만큼 뺀 예산으로 본다.</summary>
    public const int MaxEnvelopeBytes = 18;

    // C# 생성 타입이 쓰는 멤버 이름(필드 속성 이름과 겹치면 안 된다). C++ 은 SERIALIZE_FIELDS 가 만드는 것 + 생성 멤버.
    private static readonly HashSet<string> CsReservedMembers = ["Id", "WireSize", "GetWireSize", "Write", "Read", "ToBytes", "TryRead", "Empty"];
    private static readonly HashSet<string> CppReservedMembers = ["Write", "Read", "IsBlittableLayout", "kPacketId", "kWireBytes", "IsValid", "kEmpty"];

    public Dictionary<string, StructInfo> Structs { get; } = new(StringComparer.Ordinal);
    public Dictionary<string, (IdDef Def, string Output)> Ids { get; } = new(StringComparer.Ordinal);
    public Dictionary<string, (EnumDef Def, string Output)> Enums { get; } = new(StringComparer.Ordinal);

    /// <summary>yml 파일(출력 이름) → 그 파일이 쓰는 다른 파일(출력 이름). C++ include 를 만든다.</summary>
    public Dictionary<string, SortedSet<string>> FileDeps { get; } = new(StringComparer.Ordinal);

    /// <summary>태스크 종류(열거자) → 본문 구조체(task.yml 의 <c>payload</c>). 본문 = 그 구조체 New + Prev 두 개.</summary>
    public Dictionary<ValueDef, StructInfo> Payloads { get; } = new(ReferenceEqualityComparer.Instance);

    /// <summary>
    /// 빈 값 상수(C++ <c>kEmpty</c>, C# <c>Empty</c>)를 만드는 구조체 이름: 태스크 본문으로 쓰이고 <c>IsValid</c>(cppValidBy)가 있는 것.
    /// IsValid 가 없는 구조체(레벨·재화)는 기본값이 정상 상태라 "없었다"와 가를 수 없으므로 빈 값을 만들지 않는다(리뷰 C1-06).
    /// </summary>
    public HashSet<string> EmptyStructs { get; } = new(StringComparer.Ordinal);

    public StructInfo Info(StructDef def) => Structs[def.Name];

    /// <summary>열거자 중 payload 가 있는 것(태스크 종류 열거형이 아니면 빈 목록).</summary>
    public IEnumerable<(ValueDef Value, StructInfo Payload)> PayloadsOf(EnumDef def) =>
        def.Values.Where(Payloads.ContainsKey).Select(value => (value, Payloads[value]));

    public delegate void Failer(string where, string message);

    public delegate void IdentChecker(string name, string where, string what, bool cpp, bool cs);

    public delegate void DocChecker(string? doc, string where, string what);

    /// <param name="claimCpp">C++ Common 이름공간에 이름 하나를 넣는다(겹치면 그쪽이 오류를 남긴다).</param>
    /// <param name="csTopTypes">C# GameClient.Net 바로 아래 타입 이름(열거형, 상수 클래스). Packets 안 타입이 이 이름을 가리면 손 코드가 깨진다.</param>
    /// <param name="csConstNames">C# "클래스.이름" 상수. Packets 안 타입 이름이 Packets 상수와 겹치면 안 된다.</param>
    /// <param name="constValues">정수 상수 값(중립 이름 → 값). 패킷 예산 상수(<see cref="ClientSendLimitName"/>·<see cref="FrameLimitName"/>)를 여기서 읽는다.</param>
    public static WireModel Build(IReadOnlyList<SchemaFile> files, Failer fail, IdentChecker checkIdent, DocChecker checkDoc,
                                  Action<string, string> claimCpp, IReadOnlyDictionary<string, string> csTopTypes,
                                  IReadOnlyDictionary<string, string> csConstNames, IReadOnlyDictionary<string, long> constValues)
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
        var usedIds = new Dictionary<string, string>(StringComparer.Ordinal);
        var csNested = new Dictionary<string, string>(StringComparer.Ordinal);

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

        foreach (var file in files)
        {
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var def in file.AllStructs)
            {
                var info = model.Structs[def.Name];
                if (!ReferenceEquals(info.Def, def))
                {
                    continue;   // 이름이 겹친 뒤 것(위에서 오류)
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
                        fail(def.Where, $"{def.Name}: C# 이름 '{csName}' 이 바깥 타입({topAt})을 가린다(Packets 안 손 코드가 그 이름으로 엉뚱한 타입을 본다)");
                    }
                    else if (csConstNames.TryGetValue($"Packets.{csName}", out var constAt))
                    {
                        fail(def.Where, $"{def.Name}: C# 이름 'Packets.{csName}' 이 상수와 겹친다({constAt})");
                    }
                    else if (!csNested.TryAdd(csName, def.Where))
                    {
                        fail(def.Where, $"{def.Name}: C# 이름 'Packets.{csName}' 이 겹친다(처음: {csNested[csName]})");
                    }
                }

                if (def.IsPacket)
                {
                    CheckPacketIds(def, packetId, usedIds, fail, claimCpp);
                }

                model.ResolveFields(file, info, seen, fail, checkIdent, checkDoc);
                seen.Add(def.Name);
            }
        }

        model.ResolvePayloads(files, fail, claimCpp, csConstNames);
        model.CheckCycles(files, fail);
        foreach (var info in model.Structs.Values)
        {
            model.Size(info, []);
        }

        // 상한으로 정해지는 가장 긴 본문이 한 프레임에 들어가는가. 봉투는 가장 큰 것(사람 단위 18바이트)을 뺀다 -- 중계 홉이 다시 씌우는 봉투
        // 안에도 들어가야 한다. 상한 없는 문자열·바이트·목록이 있으면 계산하지 않는다(보내는 쪽이 예산을 본다, 예: FitSnapshotMails).
        // 클라이언트가 보내는 패킷은 Gateway 가 받는 상한(64KB)이 더 작아 그 값으로, 나머지는 프레임 상한(1MB)으로 본다.
        var clientLimit = constValues.TryGetValue(ClientSendLimitName, out var clientValue) ? clientValue : DefaultClientSendBodyBytes;
        var frameLimit = constValues.TryGetValue(FrameLimitName, out var frameValue) ? frameValue : DefaultFrameBodyBytes;
        foreach (var info in model.Structs.Values.Where(i => i.Def.IsPacket && i.MaxSize is not null))
        {
            var fromClient = IsSentByClient(info.Def, packetId);
            var (limit, limitName) = fromClient ? (clientLimit, ClientSendLimitName) : (frameLimit, FrameLimitName);
            var budget = limit - MaxEnvelopeBytes;
            if (info.MaxSize > budget)
            {
                var who = fromClient ? "클라이언트가 보내는 " : "";
                fail(info.Def.Where, $"{info.Name}: 상한대로 꽉 채우면 {info.MaxSize}바이트로 {who}프레임 본문 예산 {budget}(= {limitName} {limit} - 봉투 {MaxEnvelopeBytes})을 넘는다(max 를 줄인다)");
            }
        }

        return model;
    }

    // 태스크 본문(task.yml 의 payload). 열거자 하나라도 payload 가 있으면 그 열거형은 태스크 종류다: 값 0(None) 말고 모든 값에 있어야 하고
    // 0 에는 없어야 한다. 대상은 패킷이 아닌 구조체이고, 본문은 그 구조체 New + Prev 두 개다(서버
    // Core::PairedTask). C++ 은 열거자마다 <이름>Task 별칭, C# 은 상수 클래스(csConsts)에 TryRead<이름>(태스크 하나 → New·Prev)이 나간다.
    private void ResolvePayloads(IReadOnlyList<SchemaFile> files, Failer fail, Action<string, string> claimCpp,
                                 IReadOnlyDictionary<string, string> csConstNames)
    {
        foreach (var file in files)
        {
            foreach (var def in file.Enums.Where(e => e.Values.Any(v => v.Payload is not null)))
            {
                if (def.Type.Name != "uint16")
                {
                    fail(def.Where, $"{def.Name}: payload 를 쓰는 열거형(태스크 종류)은 밑 타입이 uint16 이다(Core::ITask::Kind)({def.Type.Name})");
                }

                if (def.CsName is not null && !def.CsConsts)
                {
                    fail(def.Where, $"{def.Name}: payload 를 쓰는 열거형은 C# 이 상수 클래스(csConsts: true)여야 한다(본문 읽기 함수가 그 클래스에 들어간다)");
                }

                foreach (var group in def.Groups)
                {
                    foreach (var value in group.Values)
                    {
                        var label = $"{def.Name}.{value.Name}";
                        if (value.Value == 0)
                        {
                            if (value.Payload is not null)
                            {
                                fail(value.PayloadWhere!, $"{label}: 값 0(None)은 태스크가 아니라 payload 를 쓰지 않는다");
                            }

                            continue;
                        }

                        if (value.Payload is null)
                        {
                            fail(value.Where, $"{label}: payload 가 없다(태스크 종류 열거형은 값 0 말고 모든 값에 본문 구조체를 적는다)");
                            continue;
                        }

                        if (!Structs.TryGetValue(value.Payload, out var info) || info.Def.IsPacket)
                        {
                            fail(value.PayloadWhere!, $"{label}: payload '{value.Payload}' 는 모르는 구조체다(structs 의 구조체 이름, 패킷은 안 된다)");
                            continue;
                        }

                        claimCpp($"{value.Name}Task", value.Where);
                        if (def.CsName is { } csClass && def.CsConsts && group.Cs && value.Cs)
                        {
                            if (info.CsName is null)
                            {
                                fail(value.PayloadWhere!, $"{label}: C# 에 만드는 값인데 payload 구조체 {info.Name} 이 C# 에 없다(cs: false)");
                            }

                            if (csConstNames.TryGetValue($"{csClass}.TryRead{value.Name}", out var clashAt))
                            {
                                fail(value.Where, $"{label}: C# 읽기 함수 '{csClass}.TryRead{value.Name}' 이 상수와 겹친다({clashAt})");
                            }
                        }

                        Payloads[value] = info;
                        if (info.Def.CppValidBy is not null)
                        {
                            EmptyStructs.Add(info.Name);
                        }
                        Depend(file.OutputName, info.Output);
                    }
                }
            }
        }
    }

    // 클라이언트가 보내는 패킷인가: 쓰는 PacketId 중 하나라도 대역 이름이 C2 로 시작한다(packet.yml 머리말 "이름 앞 3글자 = 보내는 노드 2 받는 노드").
    private static bool IsSentByClient(StructDef def, EnumDef? packetId) =>
        packetId is not null && def.Ids.Any(pair =>
            packetId.Groups.FirstOrDefault(g => g.Values.Any(v => v.Name == pair.Name))?.Name?.StartsWith("C2", StringComparison.Ordinal) == true);

    private static void CheckPacketIds(StructDef def, EnumDef? packetId, Dictionary<string, string> usedIds, Failer fail,
                                       Action<string, string> claimCpp)
    {
        if (def.Template && def.CsName is not null)
        {
            fail(def.Where, $"{def.Name}: ids(여러 id 를 쓰는 템플릿) 패킷은 C# 에 만들지 않는다(cs: false)");
        }

        foreach (var (id, where) in def.Ids)
        {
            if (def.Template)
            {
                claimCpp(id, where);   // using <id> = 템플릿<PacketId::id>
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

            if (def.CsName is not null && !(packetId.CsName is not null && group!.Cs && value.Cs))
            {
                fail(where, $"{def.Name}: C# 패킷인데 PacketId.{id} 가 C# 에 없다(그 대역·값의 cs: false)");
            }
        }
    }

    private void ResolveFields(SchemaFile file, StructInfo info, HashSet<string> seen, Failer fail, IdentChecker checkIdent,
                               DocChecker checkDoc)
    {
        var def = info.Def;
        var names = new Dictionary<string, string>(StringComparer.Ordinal);
        var maxNames = new HashSet<string>(StringComparer.Ordinal);
        foreach (var field in def.Fields)
        {
            var label = $"{def.Name}.{field.Name}";
            checkIdent(field.Name, field.Where, "필드", true, false);
            checkDoc(field.Doc, field.Where, label);
            checkDoc(field.MaxDoc, field.Where, label);
            if (!names.TryAdd(field.Name, field.Where))
            {
                fail(field.Where, $"{label}: 이름이 겹친다(처음: {names[field.Name]})");
            }

            var csName = char.ToUpperInvariant(field.Name[0]) + field.Name[1..];
            if (field.Name == def.Name || CppReservedMembers.Contains(field.Name))
            {
                fail(field.Where, $"{label}: C++ 에서 구조체 이름·생성 멤버({string.Join(", ", CppReservedMembers)})와 겹친다");
            }

            if (def.CsName is { } csType && (csName == csType || CsReservedMembers.Contains(csName)))
            {
                fail(field.Where, $"{label}: C# 속성 '{csName}' 이 타입 이름·생성 멤버({string.Join(", ", CsReservedMembers)})와 겹친다");
            }

            var type = Resolve(field.TypeText, field.TypeWhere, file, info, seen, fail, top: true);
            if (type is null)
            {
                continue;
            }

            info.Fields.Add(new FieldInfo(field, type));
            if (def.CsName is not null && CsMissing(type) is { } missing)
            {
                fail(field.TypeWhere, $"{label}: C# 에 만드는 {(def.IsPacket ? "패킷" : "구조체")}인데 {missing}");
            }

            if (field.Max is { } max)
            {
                if (type is not ListWire and not StringWire)
                {
                    fail(field.Where, $"{label}: max 는 목록(list<T>)·문자열(string)에만 쓴다");
                }
                else if (max < 1 || max > ushort.MaxValue)
                {
                    fail(field.Where, $"{label}: max {max} 는 1 ~ {ushort.MaxValue}(개수·길이가 uint16) 안이어야 한다");
                }
            }

            if (field.MaxName is { } maxName)
            {
                checkIdent(maxName, field.Where, "상한 이름", false, true);
                checkIdent("k" + maxName, field.Where, "상한 이름", true, false);
                if (field.Max is null)
                {
                    fail(field.Where, $"{label}: maxName 은 max 와 같이 쓴다");
                }

                if (!maxNames.Add(maxName) || names.ContainsKey("k" + maxName) || def.Fields.Any(f => f.Name == "k" + maxName))
                {
                    fail(field.Where, $"{label}: 상한 이름 '{maxName}' 이 겹친다");
                }

                if (def.CsName is not null && (CsReservedMembers.Contains(maxName) || def.Fields.Any(f => char.ToUpperInvariant(f.Name[0]) + f.Name[1..] == maxName)))
                {
                    fail(field.Where, $"{label}: C# 상한 이름 '{maxName}' 이 속성·생성 멤버와 겹친다");
                }
            }
            else if (field.MaxDoc is not null)
            {
                fail(field.Where, $"{label}: maxDoc 은 maxName 과 같이 쓴다");
            }

            if (field.Default is { } text)
            {
                CheckDefault(label, field, type, text, fail);
            }
        }

        if (def.CppValidBy is { } validBy && info.Fields.FirstOrDefault(f => f.Def.Name == validBy) is not { Type: IdWire })
        {
            fail(def.Where, $"{def.Name}: cppValidBy '{validBy}' 는 id 타입 필드여야 한다");
        }
    }

    private static void CheckDefault(string label, FieldDef field, WireType type, string text, Failer fail)
    {
        switch (type)
        {
            case PrimWire { IsInteger: true } prim:
                if (!long.TryParse(text, System.Globalization.NumberStyles.AllowLeadingSign, System.Globalization.CultureInfo.InvariantCulture, out var value)
                    || value < prim.Min || value > prim.Max)
                {
                    fail(field.Where, $"{label}: default '{text}' 이 {prim.Name} 정수가 아니거나 범위 밖이다");
                }

                break;
            case EnumWire e:
                if (!e.Def.Values.Any(v => v.Name == text))
                {
                    fail(field.Where, $"{label}: default '{text}' 는 {e.Def.Name} 열거자가 아니다");
                }

                break;
            default:
                fail(field.Where, $"{label}: default 는 정수·열거형 필드에만 쓴다");
                break;
        }
    }

    // C# 에 없는 것을 쓰면 그 이유, 아니면 null.
    private static string? CsMissing(WireType type) => type switch
    {
        ListWire list => CsMissing(list.Element),
        StructWire s when s.Info.CsName is null => $"구조체 {s.Info.Name} 이 C# 에 없다(cs: false)",
        EnumWire e when e.Def.CsName is null || e.Def.CsConsts => $"열거형 {e.Def.Name} 이 C# 열거형이 아니다(cs: false 또는 csConsts)",
        _ => null,
    };

    private WireType? Resolve(string text, string where, SchemaFile file, StructInfo owner, HashSet<string> seen, Failer fail, bool top)
    {
        if (text.StartsWith("list<", StringComparison.Ordinal) && text.EndsWith('>'))
        {
            var inner = text[5..^1];
            if (!top)
            {
                fail(where, $"{owner.Name}: 목록의 목록({text})은 쓰지 않는다");
                return null;
            }

            var element = Resolve(inner, where, file, owner, seen, fail, top: false);
            switch (element)
            {
                case null:
                    return null;
                case PrimWire { IsBool: true }:
                    fail(where, $"{owner.Name}: bool 목록은 쓸 수 없다(C++ vector<bool> 은 비트 묶음이라 원소마다 직렬화되지 않는다)");
                    return null;
                case StructWire s when s.Info.Def.Fields.Count == 0:
                    fail(where, $"{owner.Name}: 필드 없는 구조체 {s.Info.Name} 는 목록 원소가 될 수 없다(크기 0, 읽기의 거짓 개수 검사가 원소당 1바이트 이상을 가정한다)");
                    return null;
            }

            return new ListWire(element);
        }

        if (PrimWire.All.TryGetValue(text, out var prim))
        {
            return prim;
        }

        switch (text)
        {
            case "string":
                return new StringWire();
            case "bytes":
                if (!top)
                {
                    fail(where, $"{owner.Name}: bytes 목록은 쓰지 않는다");
                    return null;
                }

                return new BytesWire();
        }

        if (Ids.TryGetValue(text, out var id))
        {
            Depend(owner.Output, id.Output);
            return new IdWire(id.Def, PrimWire.All[id.Def.Type.Name], id.Output);
        }

        if (Enums.TryGetValue(text, out var e))
        {
            Depend(owner.Output, e.Output);
            return new EnumWire(e.Def, PrimWire.All[e.Def.Type.Name], e.Output);
        }

        if (Structs.TryGetValue(text, out var info))
        {
            if (info.Def.IsPacket)
            {
                fail(where, $"{owner.Name}: 패킷 {text} 는 필드 타입이 될 수 없다(데이터는 structs 에 둔다)");
                return null;
            }

            if (info.Output == file.OutputName && !seen.Contains(text))
            {
                fail(where, $"{owner.Name}: 구조체 {text} 가 이 파일에서 뒤에 정의된다(C++ 은 쓰기 전에 정의돼야 한다 -- 앞으로 옮긴다)");
                return null;
            }

            Depend(owner.Output, info.Output);
            return new StructWire(info);
        }

        fail(where, $"{owner.Name}: 모르는 타입 '{text}'(쓸 수 있는 것: {string.Join("·", PrimWire.All.Keys)}·string·bytes·list<T>, id·열거형·구조체 이름)");
        return null;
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
        var state = new Dictionary<string, int>(StringComparer.Ordinal);   // 1 = 보는 중, 2 = 끝
        var stack = new List<string>();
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
                var cycle = stack.SkipWhile(n => n != name).Append(name);
                var rel = files.First(f => f.OutputName == name).RelPath;
                fail(rel, $"파일끼리 타입 참조가 돈다({string.Join(" -> ", cycle)}). 같이 쓰는 구조체를 한 파일로 옮긴다");
                return true;
            }

            state[name] = 1;
            stack.Add(name);
            foreach (var dep in FileDeps.GetValueOrDefault(name) ?? [])
            {
                if (Visit(dep))
                {
                    return true;
                }
            }

            stack.RemoveAt(stack.Count - 1);
            state[name] = 2;
            return false;
        }
    }

    // 고정 크기·가장 긴 크기. 정의 순서가 검사된 뒤라 순환이 없지만 오류가 남은 모델에서도 끝나게 지나간 것을 기억한다.
    private void Size(StructInfo info, HashSet<string> visiting)
    {
        if (info.FixedSize is not null || info.MaxSize is not null || !visiting.Add(info.Name))
        {
            return;
        }

        int? fixedSize = 0;
        long? maxSize = 0;
        foreach (var field in info.Fields)
        {
            var (fieldFixed, fieldMax) = SizeOf(field.Type, field.Def.Max, visiting);
            fixedSize = fixedSize is { } a && fieldFixed is { } b ? a + b : null;
            maxSize = maxSize is { } c && fieldMax is { } d ? c + d : null;
        }

        info.FixedSize = fixedSize;
        info.MaxSize = maxSize;
    }

    public (int? Fixed, long? Max) SizeOf(WireType type, long? max, HashSet<string> visiting)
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
                Size(s.Info, visiting);
                return (s.Info.FixedSize, s.Info.MaxSize ?? (long?)s.Info.FixedSize);
            case ListWire list:
                var (_, elementMax) = SizeOf(list.Element, null, visiting);
                return (null, max is { } m && elementMax is { } e2 ? 2 + (m * e2) : null);
            case StringWire:
                return (null, max is { } bytes ? 2 + bytes : null);   // 길이(uint16) + 상한 바이트. 상한이 없으면 계산하지 않는다
            default:
                return (null, null);   // 바이트
        }
    }

    /// <summary>원소 하나의 고정 크기(C# 목록 크기 계산이 곱셈으로 끝나는가).</summary>
    public int? FixedSizeOf(WireType type) => SizeOf(type, null, []).Fixed;
}
