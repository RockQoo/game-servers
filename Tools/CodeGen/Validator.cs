using System.Text.RegularExpressions;

namespace CodeGen;

/// <summary>
/// 읽은 yml 전체를 검사한다. 틀린 것을 모두 모아 돌려준다(하나라도 있으면 아무 파일도 쓰지 않는다).
/// <list type="bullet">
/// <item>이름: 식별자 모양, 같은 열거형 안 이름 중복, 언어마다 같은 이름공간 안 타입·상수 이름 중복</item>
/// <item>값: 같은 열거형 안 값 중복(일부러면 alias: true), 밑 타입 범위 초과, 예약값(reserved), 대역(range) 밖</item>
/// <item>상수: 중립 이름 중복, 범위(정수 식은 생성기가 계산해 중간 값까지, 그 값이 리터럴로 나간다), 식의 {이름}이 앞에 나온 상수인지(두 언어에
/// 다 있는지), float 식의 모양(<see cref="FloatExpr"/>, float 상수만), C# 클래스가 csClasses 에 있는지</item>
/// <item>예약어: C++·C# 키워드, 서버 pch(windows.h·C 런타임)의 매크로 이름. doc 줄 끝 '\'(C++ // 주석이 다음 줄을 먹는다)</item>
/// </list>
/// </summary>
public static partial class Validator
{
    [GeneratedRegex("^[A-Za-z_][A-Za-z0-9_]*$")]
    private static partial Regex Identifier();

    [GeneratedRegex(@"\{([^{}]*)\}")]
    public static partial Regex ExprRef();

    // 그 언어에서 이름으로 못 쓰는 것(리뷰 C1-04). 생성 파일이 컴파일에서 깨지면 yml 의 파일:줄 대신 생성 파일 줄로 오류가 나므로 여기서 막는다.
    private static readonly HashSet<string> CppKeywords =
    [
        "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch", "char", "char8_t",
        "char16_t", "char32_t", "class", "compl", "concept", "const", "consteval", "constexpr", "constinit", "const_cast", "continue",
        "co_await", "co_return", "co_yield", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else", "enum", "explicit",
        "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new",
        "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register",
        "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct",
        "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned",
        "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
    ];

    private static readonly HashSet<string> CsKeywords =
    [
        "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const", "continue", "decimal",
        "default", "delegate", "do", "double", "else", "enum", "event", "explicit", "extern", "false", "finally", "fixed", "float", "for",
        "foreach", "goto", "if", "implicit", "in", "int", "interface", "internal", "is", "lock", "long", "namespace", "new", "null",
        "object", "operator", "out", "override", "params", "private", "protected", "public", "readonly", "ref", "return", "sbyte",
        "sealed", "short", "sizeof", "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true", "try", "typeof",
        "uint", "ulong", "unchecked", "unsafe", "ushort", "using", "virtual", "void", "volatile", "while",
    ];

    // 서버 pch(표준 헤더 + <winsock2.h> + <windows.h>, WIN32_LEAN_AND_MEAN·NOMINMAX)에서 값 있는 매크로라 열거자 이름 자리에서 치환돼
    // 깨지는 것. 이 설정으로 "enum class E { 이름 = 1 }" 를 이름마다 컴파일해 깨지는 것만 골랐다(2026-12-06). min·max 는 NOMINMAX 라,
    // interface·small·hyper 는 이 설정에서 정의되지 않아, SendMessage 같은 A/W 이름 바꾸기는 쓰는 곳도 같이 바뀌어 깨지지 않아 뺐다.
    // 둘째 묶음은 pch 의 <cmath>·<cstdio>·<cerrno> 등 C 런타임과 winsock 구조체 필드 매크로다(2차 리뷰 C1-04, 같은 방법으로 확인).
    // 소문자가 섞인 매크로는 전부, 대문자만인 것은 흔한 낱말만 넣었다(WM_·WSAE·HT 같은 접두사 붙은 Win32 상수는 열거자 이름으로 쓸 일이 없다).
    private static readonly HashSet<string> PchMacros =
    [
        "near", "far", "NEAR", "FAR", "IN", "OUT", "OPTIONAL", "CONST", "VOID", "DELETE", "ERROR", "TRUE", "FALSE", "NULL",
        "pascal", "cdecl", "PASCAL", "CALLBACK", "WINAPI", "APIENTRY", "IGNORE", "INFINITE", "MAX_PATH", "NO_ERROR", "NOERROR",
        "TRANSPARENT", "OPAQUE", "ABSOLUTE", "RELATIVE", "DIFFERENCE", "WINDING", "ALTERNATE",
        "DOMAIN", "SING", "OVERFLOW", "UNDERFLOW", "TLOSS", "PLOSS", "EOF", "WEOF", "NAN", "INFINITY", "BUFSIZ", "NSIG", "STRICT",
        "errno", "environ", "stdin", "stdout", "stderr", "math_errhandling", "sys_errlist", "sys_nerr", "h_errno", "h_addr",
        "s_addr", "s_host", "s_net", "s_imp", "s_impno", "s_lh", "s6_addr", "s6_bytes", "s6_words",
    ];

    /// <param name="intValues">정수 상수 이름 → 값(리터럴, 또는 생성기가 계산한 식). 정수 식은 이 값이 리터럴로 나간다(<see cref="Emitter"/>).</param>
    /// <param name="wire">구조체·패킷·id 를 푼 모델(<see cref="WireModel"/>, 검사도 거기서). 오류가 있으면 쓰지 않는다.</param>
    /// <param name="data">데이터 테이블(3단계) 모델(<see cref="DataModel"/>, 검사도 거기서).</param>
    public static List<string> Validate(IReadOnlyList<SchemaFile> files, out IReadOnlyDictionary<string, long> intValues, out WireModel wire,
                                        out DataModel data)
    {
        var errors = new List<string>();
        void Fail(string where, string message) => errors.Add($"{where}: {message}");

        // cpp·cs: 그 이름이 그 언어 코드에 그대로 나가는가(예약어·매크로 검사 대상).
        void CheckIdent(string name, string where, string what, bool cpp = true, bool cs = true)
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

            if (cpp && CppKeywords.Contains(name))
            {
                Fail(where, $"{what} '{name}' 는 C++ 예약어다");
            }

            if (cpp && PchMacros.Contains(name))
            {
                Fail(where, $"{what} '{name}' 는 서버 pch 의 매크로다(windows.h·C 런타임, 서버 pch 를 먼저 include 한 곳에서 치환돼 깨진다)");
            }

            if (cs && CsKeywords.Contains(name))
            {
                Fail(where, $"{what} '{name}' 는 C# 예약어다");
            }
        }

        // doc 은 C++ 에 "// 줄" 로 나간다. 줄 끝 '\' 는 C++ 이 다음 줄과 이어 붙여(번역 2단계) 다음 선언까지 주석이 되고 C# 은 멀쩡해
        // 두 언어가 갈린다(리뷰 C1-03). 고쳐 쓰지 않고 막는다.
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
        var csConstNames = new Dictionary<string, string>();   // "클래스.이름" -> 처음 나온 곳
        foreach (var file in files)
        {
            foreach (var def in file.CsClasses)
            {
                CheckIdent(def.Name, def.Where, "C# 클래스", cpp: false);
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
        var defined = new Dictionary<string, ConstDef>();   // 중립 이름 -> 정의. 이름이 겹치면 처음 것만(겹침은 오류)
        var constValues = new Dictionary<string, long>();   // 정수 상수의 값(리터럴, 또는 계산한 식). 식 계산이 실패한 상수는 없다
        intValues = constValues;
        foreach (var file in files)
        {
            foreach (var def in file.Consts)
            {
                ValidateConst(def);
                defined.TryAdd(def.Name, def);
            }
        }

        // C# 상수 클래스(csClasses, csConsts 열거형) 이름이 C# 열거형 이름과 겹치면 안 된다.
        foreach (var (name, where) in csClasses.Select(pair => (pair.Key, pair.Value.Where)).Concat(enumConstClasses.Select(pair => (pair.Key, pair.Value))))
        {
            if (csTypes.TryGetValue(name, out var enumAt))
            {
                Fail(where, $"C# 클래스 '{name}' 이 열거형 이름과 겹친다({enumAt})");
            }
        }

        // 구조체·패킷·id(2단계). C++ 이름은 enum·상수와 같은 Common 이름공간, C# 타입은 Packets 안에 들어가 바깥 타입 이름을 가리면 안 된다.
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
        wire = WireModel.Build(files, Fail, (name, where, what, cpp, cs) => CheckIdent(name, where, what, cpp, cs), CheckDoc,
            (name, where) => Claim(cppNames, name, where, "C++"), csTopTypes, csConstNames);

        // 데이터 테이블(3단계). 열 타입은 위 열거형·id, 범위는 위 상수를 가리킨다.
        var constFiles = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var file in files)
        {
            foreach (var def in file.Consts)
            {
                constFiles.TryAdd(def.Name, file.OutputName);
            }
        }

        data = DataModel.Build(files, wire, defined, constValues, constFiles, Fail,
            (name, where, what, cpp, cs) => CheckIdent(name, where, what, cpp, cs), CheckDoc);
        return errors;

        void ValidateEnum(EnumDef def)
        {
            CheckIdent(def.Name, def.Where, "열거형", cs: false);
            CheckDoc(def.Doc, def.Where, def.Name);
            Claim(cppNames, def.Name, def.Where, "C++");
            if (def.CsName is { } csName)
            {
                CheckIdent(csName, def.Where, "C# 이름", cpp: false);
                if (!def.CsConsts)
                {
                    Claim(csTypes, csName, def.Where, "C#");
                }
                else if (csClasses.TryGetValue(csName, out var declared) && !declared.IsStatic)
                {
                    Fail(def.Where, $"{def.Name}: csConsts 클래스 '{csName}' 은 static 인데 csClasses 에 instance 로 적혔다({declared.Where})");
                }
                else if (!enumConstClasses.TryAdd(csName, def.Where))
                {
                    // 두 열거형이 한 클래스에 상수를 섞으면 값 이름이 겹치기 쉽고, 어느 열거형 값인지도 흐려진다(리뷰 C1-05).
                    Fail(def.Where, $"{def.Name}: csConsts 클래스 '{csName}' 를 다른 열거형도 쓴다({enumConstClasses[csName]})");
                }
            }
            else if (def.CsConsts)
            {
                Fail(def.Where, $"{def.Name}: csConsts 인데 cs 가 false 다");
            }

            var reserved = new Dictionary<long, string>();
            foreach (var (value, where) in def.Reserved)
            {
                if (value < def.Type.Min || value > def.Type.Max)
                {
                    Fail(where, $"{def.Name}: 예약값 {value} 이 {def.Type.Name} 범위 밖이다");
                }

                if (!reserved.TryAdd(value, where))
                {
                    Fail(where, $"{def.Name}: 예약값 {value} 이 두 번 적혔다");
                }
            }

            var names = new Dictionary<string, string>();
            var values = new Dictionary<long, ValueDef>();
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
                    CheckIdent(value.Name, value.Where, "열거자", cs: def.CsName is not null && group.Cs && value.Cs);
                    CheckDoc(value.Doc, value.Where, label);
                    if (!names.TryAdd(value.Name, value.Where))
                    {
                        Fail(value.Where, $"{label}: 이름이 겹친다(처음: {names[value.Name]})");
                    }

                    if (def.CsConsts && group.Cs && value.Cs && def.CsName is { } constClass)
                    {
                        var qualified = $"{constClass}.{value.Name}";
                        if (!csConstNames.TryAdd(qualified, value.Where))
                        {
                            Fail(value.Where, $"{label}: C# 이름 '{qualified}' 이 겹친다(처음: {csConstNames[qualified]})");
                        }
                    }

                    if (value.Value < def.Type.Min || value.Value > def.Type.Max)
                    {
                        Fail(value.Where, $"{label}: 값 {value.Value} 이 {def.Type.Name} 범위({def.Type.Min} ~ {def.Type.Max}) 밖이다");
                    }

                    if (reserved.TryGetValue(value.Value, out var reservedAt))
                    {
                        Fail(value.Where, $"{label}: 값 {value.Value} 은 예약값이다(reserved, {reservedAt})");
                    }

                    if (group.Range is { } r && (value.Value < r.Min || value.Value > r.Max))
                    {
                        Fail(value.Where, $"{label}: 값 {value.Value} 이 대역 {group.Name} [{r.Min}, {r.Max}] 밖이다");
                    }

                    if (values.TryGetValue(value.Value, out var first))
                    {
                        if (!value.Alias)
                        {
                            Fail(value.Where, $"{label}: 값 {value.Value} 이 {first.Name} 과 겹친다(일부러면 alias: true)");
                        }
                    }
                    else
                    {
                        if (value.Alias)
                        {
                            Fail(value.Where, $"{label}: alias: true 인데 같은 값을 가진 앞 열거자가 없다");
                        }

                        values.Add(value.Value, value);
                    }
                }
            }
        }

        void ValidateConst(ConstDef def)
        {
            var label = $"상수 {def.Name}";
            CheckIdent(def.Name, def.Where, "상수", cpp: false, cs: false);
            // 식의 {이름} 은 중립 이름 하나로 푼다. 겹치면 생성물과 범위 검사가 서로 다른 상수를 볼 수 있어 막는다(2차 리뷰 C1-05).
            // 뒤 것은 더 보지 않는다(값이 앞 것을 덮지 않게).
            if (defined.TryGetValue(def.Name, out var sameName))
            {
                Fail(def.Where, $"상수 이름 '{def.Name}' 이 겹친다(처음: {sameName.Where})");
                return;
            }

            CheckIdent(def.CppName, def.Where, "C++ 상수", cs: false);
            CheckDoc(def.Doc, def.Where, label);
            if (!def.Cpp && !def.Cs)
            {
                Fail(def.Where, $"{label}: cpp·cs 둘 다 false 면 만들 곳이 없다");
            }

            if (def.Cpp)
            {
                Claim(cppNames, def.CppName, def.Where, "C++");
            }

            if (def.Cs)
            {
                CheckIdent(def.CsClass!, def.Where, "C# 클래스", cpp: false);
                CheckIdent(def.CsName!, def.Where, "C# 상수", cpp: false);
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
                    ? Convert.ToInt64(literal[2..], 16)
                    : long.Parse(literal, System.Globalization.CultureInfo.InvariantCulture);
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
                    if (!defined.TryGetValue(name, out var target))
                    {
                        Fail(def.Where, $"{label}: 식의 {{{name}}} 이 앞에 나온 상수가 아니다");
                        continue;
                    }

                    if (def.Cpp && !target.Cpp || def.Cs && !target.Cs)
                    {
                        Fail(def.Where, $"{label}: 식의 {{{name}}} 이 이 상수를 만드는 언어에 없다");
                    }

                    if (def.Type.IsInteger && !target.Type.IsInteger)
                    {
                        Fail(def.Where, $"{label}: 정수 상수의 식이 float 상수 {{{name}}} 을 쓴다");
                    }

                    if (!def.Type.IsInteger && target.Type.IsInteger)
                    {
                        // 정수끼리 먼저 만나면 정수 연산(size_t 감싸기, 정수 나눗셈)이 섞여 두 언어 값이 갈릴 수 있다(2차 리뷰 C1-06).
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
                    // 정수 식은 생성기가 직접 계산해 범위를 보고, 그 값이 리터럴로 나간다(리뷰 C1-02, 2차 리뷰 C1-01·C1-02). 식을
                    // 컴파일러에 맡기면 size 는 C++ size_t 가 음수를 조용히 감싸 큰 값이 되고 C# int 는 음수 그대로라, 둘 다 빌드되고 값만 갈린다.
                    var result = IntExpr.Evaluate(expr, name => constValues.TryGetValue(name, out var v) ? v : null, def.Type);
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
