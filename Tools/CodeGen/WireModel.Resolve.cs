namespace CodeGen;

// 필드 타입 풀기(목록·원시·문자열·바이트·id·열거형·구조체)와 필드·태스크 payload 검사.
public sealed partial class WireModel
{
    // 열거자 하나라도 payload 가 있으면 그 열거형은 태스크 종류다: 값 0(None) 말고 모든 값에 있어야 하고 0 에는 없어야 한다.
    // 대상은 패킷이 아닌 구조체다.
    private void ResolvePayloads(IReadOnlyList<SchemaFile> files, Failer fail, Action<string, string> claimCpp,
                                 IReadOnlyDictionary<string, string> csConstNames)
    {
        foreach (var file in files)
        {
            foreach (var def in file.Enums.Where(e => e.Values.Any(v => v.Payload is not null)))
            {
                if (def.Type.Name != "uint16")
                {
                    fail(def.Where,
                        $"{def.Name}: payload 를 쓰는 열거형(태스크 종류)은 밑 타입이 uint16 이다(Core::ITask::Kind)({def.Type.Name})");
                }

                if (def.CsName is not null && !def.HasCsConsts)
                {
                    fail(def.Where,
                        $"{def.Name}: payload 를 쓰는 열거형은 C# 이 상수 클래스(csConsts: true)여야 한다(본문 읽기 함수가 그 클래스에 들어간다)");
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
                            fail(value.PayloadWhere!,
                                $"{label}: payload '{value.Payload}' 는 모르는 구조체다(structs 의 구조체 이름, 패킷은 안 된다)");
                            continue;
                        }

                        claimCpp($"{value.Name}Task", value.Where);
                        if (def.CsName is { } csClass && def.HasCsConsts && group.IsInCs && value.IsInCs)
                        {
                            if (info.CsName is null)
                            {
                                fail(value.PayloadWhere!,
                                    $"{label}: C# 에 만드는 값인데 payload 구조체 {info.Name} 이 C# 에 없다(cs: false)");
                            }

                            if (csConstNames.TryGetValue($"{csClass}.TryRead{value.Name}", out var clashAt))
                            {
                                fail(value.Where,
                                    $"{label}: C# 읽기 함수 '{csClass}.TryRead{value.Name}' 이 상수와 겹친다({clashAt})");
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

    private void ResolveFields(SchemaFile file, StructInfo info, HashSet<string> seenNames, Failer fail,
        IdentChecker checkIdent,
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
            if (field.Name == def.Name || s_cppReservedMembers.Contains(field.Name))
            {
                fail(field.Where, $"{label}: C++ 에서 구조체 이름·생성 멤버({string.Join(", ", s_cppReservedMembers)})와 겹친다");
            }

            if (def.CsName is { } csType && (csName == csType || s_csReservedMembers.Contains(csName)))
            {
                fail(field.Where,
                    $"{label}: C# 속성 '{csName}' 이 타입 이름·생성 멤버({string.Join(", ", s_csReservedMembers)})와 겹친다");
            }

            var type = Resolve(field.TypeText, field.TypeWhere, file, info, seenNames, fail, isTopLevel: true);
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
                else if (max < 1 || max > UInt16.MaxValue)
                {
                    fail(field.Where, $"{label}: max {max} 는 1 ~ {UInt16.MaxValue}(개수·길이가 uint16) 안이어야 한다");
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

                if (!maxNames.Add(maxName) || names.ContainsKey("k" + maxName)
                    || def.Fields.Any(f => f.Name == "k" + maxName))
                {
                    fail(field.Where, $"{label}: 상한 이름 '{maxName}' 이 겹친다");
                }

                if (def.CsName is not null
                    && (s_csReservedMembers.Contains(maxName)
                        || def.Fields.Any(f => char.ToUpperInvariant(f.Name[0]) + f.Name[1..] == maxName)))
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

        if (def.CppValidBy is { } validBy
            && info.Fields.FirstOrDefault(f => f.Def.Name == validBy) is not { Type: IdWire })
        {
            fail(def.Where, $"{def.Name}: cppValidBy '{validBy}' 는 id 타입 필드여야 한다");
        }
    }

    private static void CheckDefault(string label, FieldDef field, WireTypeBase type, string text, Failer fail)
    {
        switch (type)
        {
            case PrimWire { IsInteger: true } prim:
                if (!Int64.TryParse(text, System.Globalization.NumberStyles.AllowLeadingSign,
                    System.Globalization.CultureInfo.InvariantCulture, out var value)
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
    private static string? CsMissing(WireTypeBase type) => type switch
    {
        ListWire list => CsMissing(list.Element),
        StructWire s when s.Info.CsName is null => $"구조체 {s.Info.Name} 이 C# 에 없다(cs: false)",
        EnumWire e when e.Def.CsName is null || e.Def.HasCsConsts =>
            $"열거형 {e.Def.Name} 이 C# 열거형이 아니다(cs: false 또는 csConsts)",
        _ => null,
    };

    private WireTypeBase? Resolve(string text, string where, SchemaFile file, StructInfo owner,
        HashSet<string> seenNames,
        Failer fail, bool isTopLevel)
    {
        if (text.StartsWith(ListPrefix, StringComparison.Ordinal) && text.EndsWith('>'))
        {
            var inner = text[ListPrefix.Length..^1];
            if (!isTopLevel)
            {
                fail(where, $"{owner.Name}: 목록의 목록({text})은 쓰지 않는다");
                return null;
            }

            var element = Resolve(inner, where, file, owner, seenNames, fail, isTopLevel: false);
            switch (element)
            {
                case null:
                    return null;
                case PrimWire { IsBool: true }:
                    fail(where, $"{owner.Name}: bool 목록은 쓸 수 없다(C++ vector<bool> 은 비트 묶음이라 원소마다 직렬화되지 않는다)");
                    return null;
                case StructWire s when s.Info.Def.Fields.Count == 0:
                    fail(where,
                        $"{owner.Name}: 필드 없는 구조체 {s.Info.Name} 는 목록 원소가 될 수 없다(크기 0, 읽기의 거짓 개수 검사가 원소당 1바이트 이상을 " +
                        $"가정한다)");
                    return null;
            }

            return new ListWire(element);
        }

        if (PrimWire.AllPrims.TryGetValue(text, out var prim))
        {
            return prim;
        }

        switch (text)
        {
            case "string":
                return new StringWire();
            case "bytes":
                if (!isTopLevel)
                {
                    fail(where, $"{owner.Name}: bytes 목록은 쓰지 않는다");
                    return null;
                }

                return new BytesWire();
        }

        if (Ids.TryGetValue(text, out var id))
        {
            Depend(owner.Output, id.Output);
            return new IdWire(id.Def, PrimWire.AllPrims[id.Def.Type.Name], id.Output);
        }

        if (Enums.TryGetValue(text, out var e))
        {
            Depend(owner.Output, e.Output);
            return new EnumWire(e.Def, PrimWire.AllPrims[e.Def.Type.Name], e.Output);
        }

        if (Structs.TryGetValue(text, out var info))
        {
            if (info.Def.IsPacket)
            {
                fail(where, $"{owner.Name}: 패킷 {text} 는 필드 타입이 될 수 없다(데이터는 structs 에 둔다)");
                return null;
            }

            if (info.Output == file.OutputName && !seenNames.Contains(text))
            {
                fail(where, $"{owner.Name}: 구조체 {text} 가 이 파일에서 뒤에 정의된다(C++ 은 쓰기 전에 정의돼야 한다 -- 앞으로 옮긴다)");
                return null;
            }

            Depend(owner.Output, info.Output);
            return new StructWire(info);
        }

        fail(where,
            $"{owner.Name}: 모르는 타입 '{text}'(쓸 수 있는 것: {string.Join("·", PrimWire.AllPrims.Keys)}" +
            $"·string·bytes·list<T>, " +
            $"id·열거형·구조체 이름)");
        return null;
    }
}
