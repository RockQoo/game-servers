using System.Text.RegularExpressions;

namespace CodeGen;

/// <summary>
/// 읽은 yml 전체를 검사한다. 틀린 것을 모두 모아 돌려준다(하나라도 있으면 아무 파일도 쓰지 않는다).
/// <list type="bullet">
/// <item>이름: 식별자 모양, 같은 열거형 안 이름 중복, 언어마다 같은 이름공간 안 타입·상수 이름 중복</item>
/// <item>값: 같은 열거형 안 값 중복(일부러면 alias: true), 밑 타입 범위 초과, 예약값(reserved), 대역(range) 밖</item>
/// <item>상수: 범위, 식의 {이름}이 앞에 나온 상수인지(두 언어에 다 있는지), C# 클래스가 csClasses 에 있는지</item>
/// </list>
/// </summary>
public static partial class Validator
{
    [GeneratedRegex("^[A-Za-z_][A-Za-z0-9_]*$")]
    private static partial Regex Identifier();

    [GeneratedRegex(@"\{([^{}]*)\}")]
    public static partial Regex ExprRef();

    public static List<string> Validate(IReadOnlyList<SchemaFile> files)
    {
        var errors = new List<string>();
        void Fail(string where, string message) => errors.Add($"{where}: {message}");

        void CheckIdent(string name, string where, string what)
        {
            if (!Identifier().IsMatch(name))
            {
                Fail(where, $"{what} '{name}' 는 식별자가 아니다");
            }
            else if (name.StartsWith('_') && name.Length > 1 && (char.IsUpper(name[1]) || name[1] == '_'))
            {
                Fail(where, $"{what} '{name}': _ + 대문자, __ 는 C++ 예약 이름이다");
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
                CheckIdent(def.Name, def.Where, "C# 클래스");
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
        var defined = new Dictionary<string, ConstDef>();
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

        return errors;

        void ValidateEnum(EnumDef def)
        {
            CheckIdent(def.Name, def.Where, "열거형");
            Claim(cppNames, def.Name, def.Where, "C++");
            if (def.CsName is { } csName)
            {
                CheckIdent(csName, def.Where, "C# 이름");
                if (!def.CsConsts)
                {
                    Claim(csTypes, csName, def.Where, "C#");
                }
                else if (csClasses.TryGetValue(csName, out var declared) && !declared.IsStatic)
                {
                    Fail(def.Where, $"{def.Name}: csConsts 클래스 '{csName}' 은 static 인데 csClasses 에 instance 로 적혔다({declared.Where})");
                }
                else
                {
                    enumConstClasses.TryAdd(csName, def.Where);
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

                if (group.Values.Count == 0)
                {
                    Fail(group.Where, $"{def.Name}: 값이 하나도 없는 대역");
                }

                foreach (var value in group.Values)
                {
                    var label = $"{def.Name}.{value.Name}";
                    CheckIdent(value.Name, value.Where, "열거자");
                    if (!names.TryAdd(value.Name, value.Where))
                    {
                        Fail(value.Where, $"{label}: 이름이 겹친다(처음: {names[value.Name]})");
                    }

                    if (def.CsConsts && group.Cs && value.Cs && def.CsName is { } constClass)
                    {
                        csConstNames.TryAdd($"{constClass}.{value.Name}", value.Where);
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
            CheckIdent(def.Name, def.Where, "상수");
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
                CheckIdent(def.CsClass!, def.Where, "C# 클래스");
                CheckIdent(def.CsName!, def.Where, "C# 상수");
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
                }

                var rest = ExprRef().Replace(expr, "");
                if (rest.Contains('{') || rest.Contains('}') || rest.Contains(';') || rest.Contains('\n'))
                {
                    Fail(def.Where, $"{label}: 식에 쓸 수 없는 문자가 있다({expr})");
                }
            }
        }
    }
}
