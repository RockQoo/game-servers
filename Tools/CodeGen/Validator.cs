using System.Text.RegularExpressions;

namespace CodeGen;

/// <summary>
/// 틀린 것을 모두 모아 돌려준다(하나라도 있으면 아무 파일도 쓰지 않는다).
/// </summary>
public static partial class Validator
{
    // const 리터럴 "0x..." 를 읽는 진법
    private const Int32 HexBase = 16;

    [GeneratedRegex("^[A-Za-z_][A-Za-z0-9_]*$")]
    private static partial Regex Identifier();

    [GeneratedRegex(@"\{([^{}]*)\}")]
    public static partial Regex ExprRef();

    // 생성 파일이 컴파일에서 깨지면 yml 의 파일:줄 대신 생성 파일 줄로 오류가 나므로 여기서 막는다.
    private static readonly HashSet<string> s_cppKeywords =
    [
        "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch",
        "char", "char8_t", "char16_t", "char32_t", "class", "compl", "concept", "const", "consteval", "constexpr",
        "constinit", "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype", "default", "delete",
        "do", "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float", "for",
        "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq",
        "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register", "reinterpret_cast",
        "requires", "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch",
        "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union",
        "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
    ];

    private static readonly HashSet<string> s_csKeywords =
    [
        "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const",
        "continue", "decimal", "default", "delegate", "do", "double", "else", "enum", "event", "explicit", "extern",
        "false", "finally", "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int", "interface",
        "internal", "is", "lock", "long", "namespace", "new", "null", "object", "operator", "out", "override", "params",
        "private", "protected", "public", "readonly", "ref", "return", "sbyte", "sealed", "short", "sizeof",
        "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true", "try", "typeof", "uint", "ulong",
        "unchecked", "unsafe", "ushort", "using", "virtual", "void", "volatile", "while",
    ];

    // 서버 pch(WIN32_LEAN_AND_MEAN·NOMINMAX 의 windows.h·winsock2.h, C 런타임)에서 열거자 이름 자리에 치환돼 깨지는 매크로. 그 설정으로
    // "enum class E { 이름 = 1 }" 를 이름마다 컴파일해 깨지는 것만 골랐다. 뺀 것: min·max(NOMINMAX), interface·small·hyper(정의 안 됨),
    // SendMessage 같은 A/W 이름 바꾸기(쓰는 곳도 같이 바뀌어 안 깨짐). 대문자만인 것은 흔한 낱말만(WM_ 같은 접두사 상수는 이름으로 쓸 일이 없다).
    private static readonly HashSet<string> s_pchMacros =
    [
        "near", "far", "NEAR", "FAR", "IN", "OUT", "OPTIONAL", "CONST", "VOID", "DELETE", "ERROR", "TRUE", "FALSE",
        "NULL", "pascal", "cdecl", "PASCAL", "CALLBACK", "WINAPI", "APIENTRY", "IGNORE", "INFINITE", "MAX_PATH",
        "NO_ERROR", "NOERROR", "TRANSPARENT", "OPAQUE", "ABSOLUTE", "RELATIVE", "DIFFERENCE", "WINDING", "ALTERNATE",
        "DOMAIN", "SING", "OVERFLOW", "UNDERFLOW", "TLOSS", "PLOSS", "EOF", "WEOF", "NAN", "INFINITY", "BUFSIZ", "NSIG",
        "STRICT", "errno", "environ", "stdin", "stdout", "stderr", "math_errhandling", "sys_errlist", "sys_nerr",
        "h_errno", "h_addr", "s_addr", "s_host", "s_net", "s_imp", "s_impno", "s_lh", "s6_addr", "s6_bytes", "s6_words",
    ];

    /// <param name="intValues">정수 상수 이름 → 값(식이면 생성기가 계산한 값).</param>
    /// <param name="wire">오류가 있으면 쓰지 않는다.</param>
    public static List<string> Validate(IReadOnlyList<SchemaFile> files,
        out IReadOnlyDictionary<string, Int64> intValues, out WireModel wire,
                                        out DataModel data)
    {
        var errors = new List<string>();
        void Fail(string where, string message) => errors.Add($"{where}: {message}");

        // cpp·cs: 그 이름이 그 언어 코드에 그대로 나가는가(예약어·매크로 검사 대상).
        void CheckIdent(string name, string where, string what, bool isInCpp = true, bool isInCs = true)
        {
            if (!Identifier().IsMatch(name))
            {
                Fail(where, $"{what} '{name}' 는 식별자가 아니다");
                return;
            }

            if (name.StartsWith('_') && name.Length > 1 && (char.IsUpper(name[1]) || name[1] == '_'))
            {
                Fail(where, $"{what} '{name}': _ + 대문자, __ 는 C++ 예약 이름이다");
            }

            if (isInCpp && s_cppKeywords.Contains(name))
            {
                Fail(where, $"{what} '{name}' 는 C++ 예약어다");
            }

            if (isInCpp && s_pchMacros.Contains(name))
            {
                Fail(where, $"{what} '{name}' 는 서버 pch 의 매크로다(windows.h·C 런타임, 서버 pch 를 먼저 include 한 곳에서 치환돼 깨진다)");
            }

            if (isInCs && s_csKeywords.Contains(name))
            {
                Fail(where, $"{what} '{name}' 는 C# 예약어다");
            }
        }

        // doc 은 C++ 에 "// 줄" 로 나간다. 줄 끝 '\' 는 C++ 이 다음 줄과 이어 붙여(번역 2단계) 다음 선언까지 주석이 되고 C# 은 멀쩡해
        // 두 언어가 갈린다. 고쳐 쓰지 않고 막는다.
        void CheckDoc(string? doc, string where, string what)
        {
            if (doc is not null && doc.Replace("\r\n", "\n").Split('\n').Any(line => line.TrimEnd().EndsWith('\\')))
            {
                Fail(where, $"{what}: doc 줄이 \\ 로 끝난다(C++ // 주석이 다음 줄을 먹는다)");
            }
        }

        // 언어마다 한 이름공간(C++ Common, C# GameClient.Net)에 들어가는 이름. 이름 -> 처음 나온 곳.
        var cppNames = new Dictionary<string, string>();
        var csTypes = new Dictionary<string, string>();
        void Claim(Dictionary<string, string> names, string name, string where, string lang)
        {
            if (!names.TryAdd(name, where))
            {
                Fail(where, $"{lang} 이름 '{name}' 이 겹친다(처음: {names[name]})");
            }
        }

        // C# 클래스 선언(csClasses). 이름 -> 정의. 여러 파일에 있으면 모양(static/instance)이 같아야 한다.
        var csClasses = new Dictionary<string, CsClassDef>();
        var enumConstClasses = new Dictionary<string, string>();
        // "클래스.이름" -> 처음 나온 곳
        var csConstNames = new Dictionary<string, string>();
        foreach (var file in files)
        {
            foreach (var def in file.CsClasses)
            {
                CheckIdent(def.Name, def.Where, "C# 클래스", isInCpp: false);
                CheckDoc(def.Doc, def.Where, $"C# 클래스 {def.Name}");
                if (csClasses.TryGetValue(def.Name, out var earlier) && earlier.IsStatic != def.IsStatic)
                {
                    Fail(def.Where, $"C# 클래스 '{def.Name}' 의 static/instance 가 {earlier.Where} 와 다르다");
                }

                csClasses.TryAdd(def.Name, def);
            }
        }

        foreach (var file in files)
        {
            foreach (var def in file.Enums)
            {
                ValidateEnum(def);
            }
        }

        // 상수: 파일 순서 + yml 순서로 앞에서부터. 식은 앞에 나온 상수만 가리킨다(C++ inline constexpr 는 정의 순서가 필요하다).
        // 중립 이름 -> 정의. 이름이 겹치면 처음 것만(겹침은 오류)
        var definedConsts = new Dictionary<string, ConstDef>();
        // 정수 상수의 값(리터럴, 또는 계산한 식). 식 계산이 실패한 상수는 없다
        var constValues = new Dictionary<string, Int64>();
        intValues = constValues;
        foreach (var file in files)
        {
            foreach (var def in file.Consts)
            {
                ValidateConst(def);
                definedConsts.TryAdd(def.Name, def);
            }
        }

        // C# 상수 클래스(csClasses, csConsts 열거형) 이름이 C# 열거형 이름과 겹치면 안 된다.
        foreach (var (name, where) in csClasses.Select(pair => (pair.Key, pair.Value.Where))
            .Concat(enumConstClasses.Select(pair => (pair.Key, pair.Value))))
        {
            if (csTypes.TryGetValue(name, out var enumAt))
            {
                Fail(where, $"C# 클래스 '{name}' 이 열거형 이름과 겹친다({enumAt})");
            }
        }

        // 구조체·패킷·id. C++ 이름은 enum·상수와 같은 Common 이름공간, C# 타입은 Packets 안에 들어가 바깥 타입 이름을 가리면 안 된다.
        var csTopTypes = new Dictionary<string, string>(csTypes);
        foreach (var (name, def) in csClasses)
        {
            csTopTypes.TryAdd(name, def.Where);
        }

        foreach (var (name, where) in enumConstClasses)
        {
            csTopTypes.TryAdd(name, where);
        }

        csTopTypes.Remove("Packets");
        wire = WireModel.Build(files, Fail,
            (name, where, what, isInCpp, isInCs) => CheckIdent(name, where, what, isInCpp, isInCs),
            CheckDoc,
            (name, where) => Claim(cppNames, name, where, "C++"), csTopTypes, csConstNames, constValues);

        // 데이터 테이블. 열 타입은 위 열거형·id, 범위는 위 상수를 가리킨다.
        var constFiles = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var file in files)
        {
            foreach (var def in file.Consts)
            {
                constFiles.TryAdd(def.Name, file.OutputName);
            }
        }

        data = DataModel.Build(files, wire, definedConsts, constValues, constFiles, Fail,
            (name, where, what, isInCpp, isInCs) => CheckIdent(name, where, what, isInCpp, isInCs), CheckDoc);
        return errors;

        void ValidateEnum(EnumDef def)
        {
            CheckIdent(def.Name, def.Where, "열거형", isInCs: false);
            CheckDoc(def.Doc, def.Where, def.Name);
            Claim(cppNames, def.Name, def.Where, "C++");
            if (def.CsName is { } csName)
            {
                CheckIdent(csName, def.Where, "C# 이름", isInCpp: false);
                if (!def.HasCsConsts)
                {
                    Claim(csTypes, csName, def.Where, "C#");
                }
                else if (csClasses.TryGetValue(csName, out var declared) && !declared.IsStatic)
                {
                    Fail(def.Where,
                        $"{def.Name}: csConsts 클래스 '{csName}' 은 static 인데 csClasses 에 instance 로 " +
                        $"적혔다({declared.Where})");
                }
                else if (!enumConstClasses.TryAdd(csName, def.Where))
                {
                    // 두 열거형이 한 클래스에 상수를 섞으면 값 이름이 겹치기 쉽고, 어느 열거형 값인지도 흐려진다.
                    Fail(def.Where, $"{def.Name}: csConsts 클래스 '{csName}' 를 다른 열거형도 쓴다({enumConstClasses[csName]})");
                }
            }
            else if (def.HasCsConsts)
            {
                Fail(def.Where, $"{def.Name}: csConsts 인데 cs 가 false 다");
            }

            var reservedValues = new Dictionary<Int64, string>();
            foreach (var (value, where) in def.ReservedValues)
            {
                if (value < def.Type.Min || value > def.Type.Max)
                {
                    Fail(where, $"{def.Name}: 예약값 {value} 이 {def.Type.Name} 범위 밖이다");
                }

                if (!reservedValues.TryAdd(value, where))
                {
                    Fail(where, $"{def.Name}: 예약값 {value} 이 두 번 적혔다");
                }
            }

            var names = new Dictionary<string, string>();
            var values = new Dictionary<Int64, ValueDef>();
            var groupNames = new HashSet<string>();
            foreach (var group in def.Groups)
            {
                if (group.Name is { } groupName && !groupNames.Add(groupName))
                {
                    Fail(group.Where, $"{def.Name}: 대역 이름 '{groupName}' 이 겹친다");
                }

                if (group.Range is { } range && (range.Min < def.Type.Min || range.Max > def.Type.Max))
                {
                    Fail(group.Where, $"{def.Name}: 대역 [{range.Min}, {range.Max}] 이 {def.Type.Name} 범위 밖이다");
                }

                CheckDoc(group.Doc, group.Where, $"{def.Name} 대역 {group.Name}");
                if (group.Values.Count == 0)
                {
                    Fail(group.Where, $"{def.Name}: 값이 하나도 없는 대역");
                }

                foreach (var value in group.Values)
                {
                    var label = $"{def.Name}.{value.Name}";
                    CheckIdent(value.Name, value.Where, "열거자",
                        isInCs: def.CsName is not null && group.IsInCs && value.IsInCs);
                    CheckDoc(value.Doc, value.Where, label);
                    if (!names.TryAdd(value.Name, value.Where))
                    {
                        Fail(value.Where, $"{label}: 이름이 겹친다(처음: {names[value.Name]})");
                    }

                    if (def.HasCsConsts && group.IsInCs && value.IsInCs && def.CsName is { } constClass)
                    {
                        var qualified = $"{constClass}.{value.Name}";
                        if (!csConstNames.TryAdd(qualified, value.Where))
                        {
                            Fail(value.Where, $"{label}: C# 이름 '{qualified}' 이 겹친다(처음: {csConstNames[qualified]})");
                        }
                    }

                    if (value.Value < def.Type.Min || value.Value > def.Type.Max)
                    {
                        Fail(value.Where,
                            $"{label}: 값 {value.Value} 이 {def.Type.Name} 범위({def.Type.Min} ~ {def.Type.Max}) 밖이다");
                    }

                    if (reservedValues.TryGetValue(value.Value, out var reservedAt))
                    {
                        Fail(value.Where, $"{label}: 값 {value.Value} 은 예약값이다(reserved, {reservedAt})");
                    }

                    if (group.Range is { } r && (value.Value < r.Min || value.Value > r.Max))
                    {
                        Fail(value.Where, $"{label}: 값 {value.Value} 이 대역 {group.Name} [{r.Min}, {r.Max}] 밖이다");
                    }

                    if (values.TryGetValue(value.Value, out var first))
                    {
                        Fail(value.Where, $"{label}: 값 {value.Value} 이 {first.Name} 과 겹친다");
                    }
                    else
                    {
                        values.Add(value.Value, value);
                    }
                }
            }
        }

        void ValidateConst(ConstDef def)
        {
            var label = $"상수 {def.Name}";
            CheckIdent(def.Name, def.Where, "상수", isInCpp: false, isInCs: false);
            // 식의 {이름} 은 중립 이름 하나로 푼다: 겹치면 생성물과 범위 검사가 서로 다른 상수를 볼 수 있다.
            // 뒤 것은 더 보지 않는다(값이 앞 것을 덮지 않게).
            if (definedConsts.TryGetValue(def.Name, out var sameName))
            {
                Fail(def.Where, $"상수 이름 '{def.Name}' 이 겹친다(처음: {sameName.Where})");
                return;
            }

            CheckIdent(def.CppName, def.Where, "C++ 상수", isInCs: false);
            CheckDoc(def.Doc, def.Where, label);
            if (!def.IsInCpp && !def.IsInCs)
            {
                Fail(def.Where, $"{label}: cpp·cs 둘 다 false 면 만들 곳이 없다");
            }

            if (def.IsInCpp)
            {
                Claim(cppNames, def.CppName, def.Where, "C++");
            }

            if (def.IsInCs)
            {
                CheckIdent(def.CsClass!, def.Where, "C# 클래스", isInCpp: false);
                CheckIdent(def.CsName!, def.Where, "C# 상수", isInCpp: false);
                if (!csClasses.ContainsKey(def.CsClass!))
                {
                    Fail(def.Where, $"{label}: C# 클래스 '{def.CsClass}' 가 csClasses 에 없다");
                }

                if (!csConstNames.TryAdd(def.CsQualified, def.Where))
                {
                    Fail(def.Where, $"{label}: C# 이름 '{def.CsQualified}' 이 겹친다(처음: {csConstNames[def.CsQualified]})");
                }
            }

            if (def.CppType is { } cppType && !Regex.IsMatch(cppType, @"^[A-Za-z_][A-Za-z0-9_:]*$"))
            {
                Fail(def.Where, $"{label}: cppType '{cppType}' 은 타입 이름이 아니다");
            }

            if (def.Literal is { } literal && def.Type.IsInteger)
            {
                var value = literal.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
                    ? Convert.ToInt64(literal[2..], HexBase)
                    : Int64.Parse(literal, System.Globalization.CultureInfo.InvariantCulture);
                if (value < def.Type.Min || value > def.Type.Max)
                {
                    Fail(def.Where, $"{label}: 값 {value} 이 {def.Type.Name} 범위({def.Type.Min} ~ {def.Type.Max}) 밖이다");
                }
                else
                {
                    constValues[def.Name] = value;
                }
            }

            if (def.Expr is { } expr)
            {
                foreach (Match match in ExprRef().Matches(expr))
                {
                    var name = match.Groups[1].Value;
                    if (!definedConsts.TryGetValue(name, out var target))
                    {
                        Fail(def.Where, $"{label}: 식의 {{{name}}} 이 앞에 나온 상수가 아니다");
                        continue;
                    }

                    if (def.IsInCpp && !target.IsInCpp || def.IsInCs && !target.IsInCs)
                    {
                        Fail(def.Where, $"{label}: 식의 {{{name}}} 이 이 상수를 만드는 언어에 없다");
                    }

                    if (def.Type.IsInteger && !target.Type.IsInteger)
                    {
                        Fail(def.Where, $"{label}: 정수 상수의 식이 float 상수 {{{name}}} 을 쓴다");
                    }

                    if (!def.Type.IsInteger && target.Type.IsInteger)
                    {
                        // 정수끼리 먼저 만나면 정수 연산(size_t 감싸기, 정수 나눗셈)이 섞여 두 언어 값이 갈릴 수 있다.
                        Fail(def.Where, $"{label}: float 식이 float 이 아닌 상수 {{{name}}} 를 쓴다");
                    }
                }

                var rest = ExprRef().Replace(expr, "");
                if (rest.Contains('{') || rest.Contains('}') || rest.Contains(';') || rest.Contains('\n'))
                {
                    Fail(def.Where, $"{label}: 식에 쓸 수 없는 문자가 있다({expr})");
                }
                else if (def.Type.IsInteger)
                {
                    // 정수 식을 컴파일러에 맡기면 size 는 C++ size_t 가 음수를 조용히 감싸 큰 값이 되고 C# int 는 음수 그대로라, 둘 다 빌드되고 값만 갈린다.
                    var result =
                        IntExpr.Evaluate(expr, name => constValues.TryGetValue(name, out var v) ? v : null, def.Type);
                    if (result.Error is { } error)
                    {
                        Fail(def.Where, $"{label}: {error}");
                    }
                    else if (result.Value is { } value)
                    {
                        constValues[def.Name] = value;
                    }
                }
                else if (FloatExpr.Check(expr) is { } floatError)
                {
                    Fail(def.Where, $"{label}: {floatError}");
                }
            }
        }
    }
}
