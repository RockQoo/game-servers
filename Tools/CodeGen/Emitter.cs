using System.Globalization;
using System.Text;

namespace CodeGen;

/// <summary><see cref="Dir"/>는 저장소 루트 기준이고 생성기가 통째로 맡는다(원본에 없는 파일을 지운다, 그래서 이름이 Gen 이어야 한다).</summary>
public sealed record Target(string Dir, string Namespace)
{
    /// <summary>Directory.Build.props 의 SrcRoot 와 같아야 한다.</summary>
    public const string CppIncludeRoot = "Src/";

    public string IncludeDir =>
        Dir.StartsWith(CppIncludeRoot, StringComparison.Ordinal) ? Dir[CppIncludeRoot.Length..] : Dir;
}

/// <summary>
/// yml 파일 하나 → 언어마다 파일 하나. 출력은 결정적이어야 한다(--check 가 바이트로 비교): 시각·절대 경로 같은 실행마다 바뀌는 값을 넣지 않는다.
/// 줄끝은 CRLF(.gitattributes 가 Gen 을 eol=crlf 로 고정), UTF-8 BOM 없음.
/// </summary>
public static partial class Emitter
{
    public const string NewLine = "\r\n";

    // 출력 코드의 들여쓰기 깊이(한 깊이 = 공백 SpacesPerIndent 칸). 1·2 는 허용 숫자라 숫자 그대로 쓴다.
    private const Int32 Indent3 = 3;
    private const Int32 Indent4 = 4;
    private const Int32 SpacesPerIndent = 4;

    // const 리터럴 "0x..." 를 읽는 진법
    private const Int32 HexBase = 16;

    private static string Header(SchemaFile file) =>
        $"// 자동 생성 — 고치지 말 것, 원본: {file.RelPath}" + NewLine +
        "// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen)." + NewLine;

    // ---- C++ ----

    /// <param name="constFiles">상수 이름 → 그 상수가 있는 yml 의 출력 이름(다른 파일 상수를 float 식에서 쓰면 그 헤더를 include 한다).</param>
    /// <param name="intValues">정수 상수 이름 → 값(<see cref="Validator.Validate"/>가 계산).</param>
    public static string Cpp(SchemaFile file, Target target, IReadOnlyDictionary<string, string> constFiles,
                             IReadOnlyDictionary<string, Int64> intValues, WireModel wire)
    {
        var w = new Writer();
        w.Raw(Header(file));
        w.Line("#pragma once");
        w.Line();

        var consts = file.Consts.Where(c => c.IsInCpp).ToList();
        CppIncludes(w, file, target, constFiles, wire, consts);
        w.Line();
        w.Line($"namespace {target.Namespace}");
        w.Line("{");
        var isFirst = true;
        CppEnums(w, file, ref isFirst);
        CppConsts(w, consts, intValues, ref isFirst);
        CppWire(w, file, wire, isFirst);
        w.Line("}");

        var usings = file.Enums.Where(e => e.HasCppGlobalUsing).ToList();
        if (usings.Count > 0)
        {
            w.Line();
            w.Line($"// `{target.Namespace}::` 없이 바로 쓰기 위한 전역 노출. enum class 라 열거자는 여전히 타입 이름으로 한정한다.");
            foreach (var def in usings)
            {
                w.Line($"using {target.Namespace}::{def.Name};");
            }
        }

        return w.ToString();
    }

    private static void CppIncludes(Writer w, SchemaFile file, Target target,
                                    IReadOnlyDictionary<string, string> constFiles, WireModel wire,
                                    List<ConstDef> consts)
    {
        var stdIncludes = new SortedSet<string>(StringComparer.Ordinal) { "cstdint" };
        if (consts.Any(c => c.Type.IsSize))
        {
            stdIncludes.Add("cstddef");
        }

        if (file.Enums.Any(e => e.HasCppValues || e.HasCppNames))
        {
            stdIncludes.Add("array");
        }

        var includes = new SortedSet<string>(file.CppIncludes, StringComparer.Ordinal);
        if (file.Enums.Any(e => e.HasCppNames))
        {
            includes.Add("Server/Core/Src/Base/EnumNames.h");
        }

        CppWireIncludes(file, target, wire, stdIncludes, includes);
        foreach (var header in stdIncludes)
        {
            w.Line($"#include <{header}>");
        }

        // 정수 식은 값이 리터럴로 나가 다른 헤더가 필요 없다(주석의 이름은 참고용).
        foreach (var def in consts.Where(c => c.Expr is not null && !c.Type.IsInteger))
        {
            foreach (var name in Refs(def.Expr!))
            {
                if (constFiles.TryGetValue(name, out var output) && output != file.OutputName)
                {
                    includes.Add($"{target.IncludeDir}/{output}.h");
                }
            }
        }

        if (includes.Count > 0)
        {
            w.Line();
            foreach (var include in includes)
            {
                w.Line($"#include \"{include}\"");
            }
        }
    }

    private static void CppEnums(Writer w, SchemaFile file, ref bool isFirst)
    {
        foreach (var def in file.Enums)
        {
            if (!isFirst)
            {
                w.Line();
            }

            isFirst = false;
            CppEnum(w, def);
            if (def.HasCppValues)
            {
                CppEnumValues(w, def);
            }

            if (def.HasCppNames)
            {
                CppEnumNames(w, def);
            }
        }
    }

    private static void CppEnumValues(Writer w, EnumDef def)
    {
        w.Line();
        w.Line(1, $"// {def.Name} 의 값 전부(선언 순서). yml 에 값을 더하면 이 목록도 같이 늘어난다.");
        w.Line(1,
            $"inline constexpr std::array " +
            $"k{def.Name}Values{{{string.Join(", ", def.Values.Select(v => $"{def.Name}::{v.Name}"))}}};");
        w.Line();
        w.Line(1, "// 받은 값(와이어·DB·csv)이 정의 안인지. 값을 더하면 같이 늘어나 손으로 따라 고칠 곳이 없다.");
        w.Line(1, $"[[nodiscard]] constexpr bool IsKnown(const {def.Name} value) noexcept");
        w.Line(1, "{");
        w.Line(2, "switch (value)");
        w.Line(2, "{");
        foreach (var value in def.Values)
        {
            w.Line(2, $"case {def.Name}::{value.Name}:");
        }

        w.Line(Indent3, "return true;");
        w.Line(2, "}");
        w.Line(2, "return false;");
        w.Line(1, "}");
    }

    private static void CppEnumNames(Writer w, EnumDef def)
    {
        w.Line();
        w.Line(1, $"// {def.Name} 의 이름 표(csv·로그 글자 = 값 이름의 snake_case, 선언 순서). Core::FindEnum·NameOf 로 찾는다.");
        w.Line(1, $"inline constexpr std::array k{def.Name}Names{{");
        foreach (var value in def.Values)
        {
            w.Line(2, $"Core::EnumName{{\"{EmitterData.Snake(value.Name)}\", {def.Name}::{value.Name}}},");
        }

        w.Line(1, "};");
    }

    private static void CppConsts(Writer w, List<ConstDef> consts, IReadOnlyDictionary<string, Int64> intValues,
                                  ref bool isFirst)
    {
        foreach (var def in consts)
        {
            if (!isFirst)
            {
                w.Line();
            }

            isFirst = false;
            CppComment(w, 1, def.Doc);
            var type = def.CppType ?? def.Type.Cpp;
            var (value, note) = ConstValue(def, intValues, isCpp: true, name => "k" + name);
            w.Line(1, (def.CppType is null
                ? $"inline constexpr {type} {def.CppName} = {value};"
                : $"inline constexpr {type} {def.CppName}{{{value}}};") + note);
        }
    }

    private static void CppEnum(Writer w, EnumDef def)
    {
        CppComment(w, 1, def.Doc);
        w.Line(1, $"enum class {def.Name} : {def.Type.Cpp}");
        w.Line(1, "{");
        var isFirstGroup = true;
        foreach (var group in def.Groups)
        {
            if (!isFirstGroup)
            {
                w.Line();
            }

            isFirstGroup = false;
            if (GroupTitle(group) is { } title)
            {
                w.Line(2, title);
            }

            CppComment(w, 2, group.Doc);
            foreach (var value in group.Values)
            {
                CppComment(w, 2, value.Doc);
                w.Line(2,
                    $"{value.Name} = {IntLiteral(value.Value, value.IsHex, value.HexDigits, def.Type, isCpp: true)},");
            }
        }

        if (ReservedLine(def, isCs: false) is { } reserved)
        {
            w.Line();
            w.Line(2, reserved);
        }

        w.Line(1, "};");
    }

    private static void CppComment(Writer w, Int32 indent, string? doc)
    {
        foreach (var line in DocLines(doc))
        {
            w.Line(indent, line.Length == 0 ? "//" : "// " + line);
        }
    }

    // ---- C# ----

    public static string Cs(SchemaFile file, Target target, IReadOnlyDictionary<string, CsClassDef> classes,
                            IReadOnlyDictionary<string, ConstDef> allConsts,
                            IReadOnlyDictionary<string, Int64> intValues, WireModel wire)
    {
        var w = new Writer();
        w.Raw(Header(file));
        w.Line($"namespace {target.Namespace};");
        var hasAny = false;

        foreach (var def in file.Enums.Where(e => e.CsName is not null))
        {
            w.Line();
            hasAny = true;
            if (def.HasCsConsts)
            {
                CsConstEnum(w, def, wire);
            }
            else
            {
                CsEnum(w, def);
            }
        }

        var consts = file.Consts.Where(c => c.IsInCs).ToList();
        foreach (var className in consts.Select(c => c.CsClass!).Distinct())
        {
            w.Line();
            hasAny = true;
            var cls = classes[className];
            CsDoc(w, 0, cls.Doc);
            w.Line(cls.IsStatic ? $"public static partial class {className}" : $"public partial class {className}");
            w.Line("{");
            var isFirst = true;
            foreach (var def in consts.Where(c => c.CsClass == className))
            {
                if (!isFirst)
                {
                    w.Line();
                }

                isFirst = false;
                CsDoc(w, 1, def.Doc);
                var (value, note) = ConstValue(def, intValues, isCpp: false, name => allConsts[name].CsQualified);
                w.Line(1, $"public const {def.Type.Cs} {def.CsName} = {value};{note}");
            }

            w.Line("}");
        }

        CsWire(w, file, wire, ref hasAny);
        return hasAny ? w.ToString() : "";
    }

    private static void CsEnum(Writer w, EnumDef def)
    {
        CsDoc(w, 0, def.Doc);
        w.Line($"public enum {def.CsName} : {def.Type.Cs}");
        w.Line("{");
        var isFirstGroup = true;
        foreach (var group in def.Groups.Where(g => g.IsInCs))
        {
            var values = group.Values.Where(v => v.IsInCs).ToList();
            if (values.Count == 0)
            {
                continue;
            }

            if (!isFirstGroup)
            {
                w.Line();
            }

            isFirstGroup = false;
            if (GroupTitle(group) is { } title)
            {
                w.Line(1, title);
            }

            foreach (var line in DocLines(group.Doc))
            {
                w.Line(1, line.Length == 0 ? "//" : "// " + line);
            }

            foreach (var value in values)
            {
                CsDoc(w, 1, value.Doc);
                w.Line(1,
                    $"{value.Name} = {IntLiteral(value.Value, value.IsHex, value.HexDigits, def.Type, isCpp: false)},");
            }
        }

        if (ReservedLine(def, isCs: true) is { } reserved)
        {
            w.Line();
            w.Line(1, reserved);
        }

        w.Line("}");
    }

    /// <summary>csConsts: C# 에서 enum 대신 static partial class 의 상수(와이어 값을 정수 그대로 다루는 쪽, 예: TaskKinds).</summary>
    private static void CsConstEnum(Writer w, EnumDef def, WireModel wire)
    {
        w.Line(wire.PayloadsOf(def).Any()
            ? $"// {def.Name}(Schema 열거형)의 값과 종류마다 본문 읽기(payload 구조체 New + Prev). 공통 읽기 TryReadPaired 는 손 코드 쪽 " +
            $"partial 클래스에 있다."
            : $"// {def.Name}(Schema 열거형)의 값. 손 코드 쪽 partial 클래스가 본문 해석 함수를 가진다.");
        w.Line($"public static partial class {def.CsName}");
        w.Line("{");
        var isFirst = true;
        foreach (var value in def.Groups.Where(g => g.IsInCs).SelectMany(g => g.Values).Where(v => v.IsInCs))
        {
            if (!isFirst && value.Doc is not null)
            {
                w.Line();
            }

            isFirst = false;
            CsDoc(w, 1, value.Doc);
            w.Line(1,
                $"public const {def.Type.Cs} {value.Name} = " +
                $"{IntLiteral(value.Value, value.IsHex, value.HexDigits, def.Type, isCpp: false)};");
        }

        CsPayloadReaders(w, def, wire);
        w.Line("}");
    }

    private static void CsDoc(Writer w, Int32 indent, string? doc)
    {
        var lines = DocLines(doc).Select(EscapeXml).ToList();
        if (lines.Count == 0)
        {
            return;
        }

        if (lines.Count == 1)
        {
            w.Line(indent, $"/// <summary>{lines[0]}</summary>");
            return;
        }

        w.Line(indent, "/// <summary>");
        foreach (var line in lines)
        {
            w.Line(indent, line.Length == 0 ? "///" : "/// " + line);
        }

        w.Line(indent, "/// </summary>");
    }

    private static string EscapeXml(string text) =>
        text.Replace("&", "&amp;").Replace("<", "&lt;").Replace(">", "&gt;");

    // ---- 공통 ----

    private static string? GroupTitle(GroupDef group) => group.Name is null
        ? null
        : group.Range is { } r ? $"// ---- {group.Name} ({r.Min} ~ {r.Max}) ----" : $"// ---- {group.Name} ----";

    // C# 은 만들지 않는 대역(cs: false)의 range 안 예약값을 뺀다. 어느 대역 range 에도 들지 않는 값은 양쪽에 둔다.
    private static string? ReservedLine(EnumDef def, bool isCs)
    {
        var values = def.ReservedValues.Select(r => r.Value)
            .Where(value =>
                !isCs || !def.Groups.Any(g => !g.IsInCs && g.Range is { } r && value >= r.Min && value <= r.Max))
            .Order()
            .ToList();
        return values.Count == 0 ? null : $"// 예약(쓰지 않는 값, 재사용 금지): {string.Join(", ", values)}";
    }

    private static IEnumerable<string> DocLines(string? doc)
    {
        if (string.IsNullOrWhiteSpace(doc))
        {
            return [];
        }

        return doc.Replace("\r\n", "\n").TrimEnd().Split('\n').Select(line => line.TrimEnd());
    }

    public static IEnumerable<string> Refs(string expr) =>
        Validator.ExprRef().Matches(expr).Select(match => match.Groups[1].Value);

    private static string Substitute(string expr, Func<string, string> name) =>
        Validator.ExprRef().Replace(expr, match => name(match.Groups[1].Value));

    // 정수 식은 식을 그대로 내면 피연산자 타입·리터럴 뜻이 언어마다 달라 값이 갈리므로 계산한 값을 내고 식은 주석으로만 남긴다.
    // float 식은 FloatExpr 모양 검사를 거쳐 그대로 낸다.
    private static (string Value, string Note) ConstValue(ConstDef def, IReadOnlyDictionary<string, Int64> intValues,
        bool isCpp,
                                                          Func<string, string> name)
    {
        if (def.Expr is not { } expr)
        {
            return (Literal(def.Literal!, def.Type, isCpp), "");
        }

        return def.Type.IsInteger
            ? (IntLiteral(intValues[def.Name], false, 0, def.Type, isCpp), " // = " + Substitute(expr, name))
            : (Substitute(expr, name), "");
    }

    private static string Literal(string literal, TypeInfo type, bool isCpp)
    {
        if (!type.IsInteger)
        {
            var number = (float)double.Parse(literal, NumberStyles.Float, CultureInfo.InvariantCulture);
            var text = number.ToString("R", CultureInfo.InvariantCulture);
            if (!text.Contains('.') && !text.Contains('E'))
            {
                text += ".0";
            }

            return text + "f";
        }

        var isHex = literal.StartsWith("0x", StringComparison.OrdinalIgnoreCase);
        var value = isHex ? Convert.ToInt64(literal[2..], HexBase) : Int64.Parse(literal, CultureInfo.InvariantCulture);
        return IntLiteral(value, isHex, isHex ? literal.Length - 2 : 0, type, isCpp);
    }

    private static string IntLiteral(Int64 value, bool isHex, Int32 digits, TypeInfo type, bool isCpp)
    {
        var text = isHex && value >= 0
            ? "0x" + value.ToString("X" + digits, CultureInfo.InvariantCulture)
            : value.ToString(CultureInfo.InvariantCulture);
        // C++ 은 int 범위를 넘는 리터럴이 long long 이 되도록 접미사를 붙인다(int64 상수).
        return isCpp && type.Name == "int64" && (value > Int32.MaxValue || value < Int32.MinValue) ? text + "LL" : text;
    }

    private sealed class Writer
    {
        private readonly StringBuilder _text = new();

        public void Raw(string text) => _text.Append(text);

        public void Line(string text = "") => _text.Append(text).Append(NewLine);

        public void Line(Int32 indent, string text) => Line(new string(' ', indent * SpacesPerIndent) + text);

        public override string ToString() => _text.ToString();
    }
}
