using System.Globalization;
using System.Text;

namespace CodeGen;

/// <summary>
/// 데이터 테이블(<see cref="DataModel"/>) → C++·C# GameData. 표 안 특수 검사·공개 타입(spec) 만들기·표 사이 검사는 사람 코드(훅)다.
/// 오류 문구는 손 코드 시절 그대로다("파일:줄 열 이유").
/// </summary>
public static partial class EmitterData
{
    private const string NewLine = Emitter.NewLine;

    // 출력 코드의 들여쓰기 깊이(한 깊이 = 공백 SpacesPerIndent 칸). 1·2 는 허용 숫자라 숫자 그대로 쓴다.
    private const Int32 Indent3 = 3;
    private const Int32 Indent4 = 4;
    private const Int32 Indent5 = 5;
    private const Int32 SpacesPerIndent = 4;

    // 한글 음절 첫 글자(가)와 종성 가짓수(받침 없음 포함). (글자 - 첫 글자) 를 종성 가짓수로 나눈 나머지가 0 이면 받침이 없다.
    private const Int32 HangulSyllableFirst = 0xAC00;
    private const Int32 HangulFinalCount = 28;

    private static string Header(SchemaFile file) =>
        $"// 자동 생성 — 고치지 말 것, 원본: {file.RelPath}" + NewLine +
        "// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen)." + NewLine;

    // ================= 공통 =================

    private static string ReaderName(TableInfo table, ColumnInfo col) =>
        $"Read{DataModel.Pascal(table.Name)}{DataModel.Pascal(col.Name)}";

    private static List<(string Text, string Value)> EnumTexts(ColumnInfo col, bool isCs) =>
        col.Enum!.Values.Where(v => !isCs || v.IsInCs)
            .Select(v => (col.Names == EnumNames.Exact ? v.Name : Snake(v.Name), v.Name)).ToList();

    public static string Snake(string name)
    {
        var text = new StringBuilder();
        for (var i = 0; i < name.Length; i++)
        {
            if (char.IsUpper(name[i]) && i > 0)
            {
                text.Append('_');
            }

            text.Append(char.ToLowerInvariant(name[i]));
        }

        return text.ToString();
    }

    // 한글 받침이 있으면 withFinal(은·이), 없으면 withoutFinal(는·가). 한글이 아니면 withFinal.
    public static string Josa(string word, string withFinal, string withoutFinal)
    {
        var last = word.Length > 0 ? word[^1] : ' ';
        if (last is >= '\uAC00' and <= '\uD7A3')
        {
            return word + ((last - HangulSyllableFirst) % HangulFinalCount == 0 ? withoutFinal : withFinal);
        }

        return word + withFinal;
    }

    private static string IntText(Int64 value, bool isCpp)
    {
        var text = value.ToString(CultureInfo.InvariantCulture);
        return isCpp && (value > Int32.MaxValue || value < Int32.MinValue) ? text + "LL" : text;
    }

    private static string FloatText(string literal)
    {
        var number = (float)double.Parse(literal, NumberStyles.Float, CultureInfo.InvariantCulture);
        var text = number.ToString("R", CultureInfo.InvariantCulture);
        if (!text.Contains('.') && !text.Contains('E'))
        {
            text += ".0";
        }

        return text + "f";
    }

    private static string CppString(string text) => "\"" + Escape(text) + "\"";

    private static string CsString(string text) => "\"" + Escape(text) + "\"";

    private static string Escape(string text) =>
        text.Replace("\\", "\\\\").Replace("\"", "\\\"").Replace("\n", "\\n").Replace("\r", "\\r").Replace("\t", "\\t");

    // std::format 문자열 안 글자(중괄호는 두 겹).
    private static string Fmt(string text) => Escape(text).Replace("{", "{{").Replace("}", "}}");

    // C# 보간 문자열 안 글자. keyDup 의 {} 는 두 겹이 되어 나중에 바꾼다.
    private static string CsInterp(string text) => Escape(text).Replace("{", "{{").Replace("}", "}}");

    private static string OneLine(string text) =>
        string.Join(" ", text.Replace("\r\n", "\n").Split('\n').Select(l => l.Trim()).Where(l => l.Length > 0));

    private static string EscapeXml(string text) =>
        text.Replace("&", "&amp;").Replace("<", "&lt;").Replace(">", "&gt;");

    private static void Comment(Writer w, Int32 indent, string? doc)
    {
        if (string.IsNullOrWhiteSpace(doc))
        {
            return;
        }

        foreach (var line in doc.Replace("\r\n", "\n").TrimEnd().Split('\n').Select(l => l.TrimEnd()))
        {
            w.Line(indent, line.Length == 0 ? "//" : "// " + line);
        }
    }

    private static void CsDoc(Writer w, Int32 indent, string? doc)
    {
        if (string.IsNullOrWhiteSpace(doc))
        {
            return;
        }

        var lines = doc.Replace("\r\n", "\n").TrimEnd().Split('\n').Select(l => EscapeXml(l.TrimEnd())).ToList();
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

    private sealed class Writer
    {
        private readonly StringBuilder _text = new();

        public void Raw(string text) => _text.Append(text);

        public void Line(string text = "") => _text.Append(text).Append(NewLine);

        public void Line(Int32 indent, string text) => Line(new string(' ', indent * SpacesPerIndent) + text);

        public override string ToString() => _text.ToString();
    }
}
