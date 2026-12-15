using System.Globalization;
using System.Text;

namespace CodeGen;

/// <summary>
/// 데이터 테이블(<see cref="DataModel"/>) → C++·C# GameData. 표 안 특수 검사·공개 타입(spec) 만들기·표 사이 검사는 사람 코드(훅)다.
/// 오류 문구는 손 코드 시절 그대로다("파일:줄 열 이유").
/// </summary>
public static class EmitterData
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

    // ================= C++ =================

    private static string CppType(ColumnInfo col, bool shouldWrapOptional = true)
    {
        var type = col.Kind switch
        {
            ColumnKind.Int => col.Prim!.Cpp,
            ColumnKind.Float => "float",
            ColumnKind.String => "std::string",
            ColumnKind.Id => $"Common::{col.Id!.Name}",
            ColumnKind.Enum => $"Common::{col.Enum!.Name}",
            _ => $"std::vector<{CppType(col.Item!)}>",
        };
        return shouldWrapOptional && col.Def.IsOptional ? $"std::optional<{type}>" : type;
    }

    private static TableLangDef Cpp(TableInfo table) => table.Def.Cpp!;

    private static string CppPublic(TableInfo table) => Cpp(table).SpecType ?? Cpp(table).Row;

    private static string CppMember(TableInfo table) => "_" + table.Camel;

    public static string CppHeader(DataModel model, SchemaFile file)
    {
        var tables = model.Tables.Where(t => t.Def.Cpp is not null).ToList();
        var w = new Writer();
        w.Raw(Header(file));
        w.Line("#pragma once");
        w.Line();
        w.Line("// 데이터 테이블(Shared/Data/*.csv) 읽기. 행 구조체·표 클래스·GameData 는 생성물이고, 표 안 특수 검사·공개 타입(spec) 만들기(OnLoaded)와");
        w.Line(
            "// 표 사이 검사·파생 값(PostLoad)은 사람 코드다(Data/<표 클래스>.cpp, GameData::PostLoad 는 Data/PostLoad.cpp). 쓰는 곳은 " +
            "Data/GameData.h.");
        w.Line();
        foreach (var output in model.CppOutputs)
        {
            w.Line($"#include \"Server/Common/Gen/{output}.h\"");
        }

        if (file.CppIncludes.Count > 0)
        {
            w.Line();
            foreach (var include in file.CppIncludes)
            {
                w.Line($"#include \"{include}\"");
            }
        }

        w.Line();
        w.Line("namespace Core");
        w.Line("{");
        w.Line(1, "class CsvFile;");
        w.Line("}");
        w.Line();
        w.Line("class GameData;");
        foreach (var table in tables)
        {
            w.Line();
            CppRow(w, table);
            w.Line();
            CppTableClass(w, table);
        }

        w.Line();
        CppGameDataClass(w, tables);
        return w.ToString();
    }

    private static void CppRow(Writer w, TableInfo table)
    {
        var lang = Cpp(table);
        Comment(w, 0,
            $"{table.Def.Csv} 한 줄(csv 그대로, 읽기 " +
            $"전용).{(lang.SpecType is { } spec ? $" 쓰는 곳은 공개 타입 {spec}(사람 코드가 이 행으로 만든다)." : "")}");
        w.Line($"struct {lang.Row}");
        w.Line("{");
        if (table.Key is { } key)
        {
            w.Line(1, $"using Key = {CppType(key)};");
            w.Line();
        }

        foreach (var col in table.Columns.Where(c => c.IsInCpp))
        {
            Comment(w, 1, ColumnDoc(col));
            w.Line(1, $"{CppType(col)} {col.CppField}{{}};");
        }

        w.Line("};");
    }

    // 열 주석: doc + 범위·선택 열 요약(사람이 표를 고칠 때 보는 것).
    private static string ColumnDoc(ColumnInfo col)
    {
        var notes = new List<string>();
        if (col.Min is not null && col.Max is not null)
        {
            notes.Add($"{col.Min.Text}~{col.Max.Text}");
        }

        if (col.Item is { Min: not null, Max: not null } item)
        {
            notes.Add($"항목 {item.Min.Text}~{item.Max.Text}, {col.MinCount?.Text}~{col.MaxCount?.Text}개, | 로 구분");
        }

        if (col.Ref is { } target)
        {
            notes.Add($"{target.Def.Csv} 의 {target.Key!.Name}");
        }

        if (col.Default is not null)
        {
            notes.Add($"열이 없으면 {col.Default}");
        }

        if (col.Empty is not null)
        {
            notes.Add($"빈 칸이면 {col.Empty}");
        }

        if (col.Def.IsOptional)
        {
            notes.Add("열이 없거나 비면 없음");
        }

        var head = $"{col.Name}{(notes.Count > 0 ? $"({string.Join(", ", notes)})" : "")}";
        return col.Def.Doc is { } doc ? $"{head}: {doc}" : head;
    }

    private static void CppTableClass(Writer w, TableInfo table)
    {
        var lang = Cpp(table);
        var row = lang.Row;
        Comment(w, 0, $"Shared/Data/{table.Def.Csv}.{(table.Def.Doc is { } doc ? NewLine + doc : "")}");
        w.Line($"class {table.Def.Table} final");
        w.Line("{");
        w.Line("public:");
        w.Line(1, table.HasHook(lang, "onLoaded")
            ? "// 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 보고 끝에 OnLoaded(사람 코드)를 부른다. 틀리면 파일:줄과 함께 던진다."
            : "// 줄마다 형식·범위·열거형·목록·선택 열, 키 겹침을 본다. 틀리면 파일:줄과 함께 던진다.");
        w.Line(1, "void Load(const Core::CsvFile& file);");
        if (table.HasHook(lang, "postLoad"))
        {
            w.Line();
            w.Line(1, "// 사람 코드: 다 읽고 ref 검사가 끝난 뒤(GameData::PostLoad 가 부른다). 표 사이 검사·파생 값.");
            w.Line(1, "void PostLoad(const GameData& data);");
        }

        w.Line();
        if (lang.SpecType is { } spec)
        {
            w.Line(1, $"// 공개 타입 {spec}(사람 코드가 OnLoaded·PostLoad 에서 _specs 에 채운다). 없으면 nullptr.");
            w.Line(1, $"[[nodiscard]] const {spec}* Find(const {spec}::Key key) const noexcept;");
            w.Line(1, $"[[nodiscard]] std::span<const {spec}> All() const noexcept {{ return _specs; }}");
            w.Line();
            w.Line(1, "// csv 행 그대로(줄 순서).");
            if (table.Key is not null)
            {
                w.Line(1, $"[[nodiscard]] const {row}* FindRow(const {row}::Key key) const noexcept;");
            }

            w.Line(1, $"[[nodiscard]] std::span<const {row}> Rows() const noexcept {{ return _rows; }}");
        }
        else
        {
            w.Line(1, "// 행(줄 순서). 없으면 nullptr.");
            w.Line(1,
                $"[[nodiscard]] const {row}* Find(const {row}::Key key) const noexcept {{ return FindRow(key); }}");
            w.Line(1, $"[[nodiscard]] std::span<const {row}> All() const noexcept {{ return _rows; }}");
            w.Line(1, $"[[nodiscard]] const {row}* FindRow(const {row}::Key key) const noexcept;");
            w.Line(1, $"[[nodiscard]] std::span<const {row}> Rows() const noexcept {{ return _rows; }}");
        }

        w.Line();
        w.Line(1, $"// \"{table.Def.Csv}:3 열\" -- Rows()[index] 줄의 위치(사람 코드의 오류 문구 앞에 붙인다).");
        w.Line(1, "[[nodiscard]] std::string Where(const size_t index, const std::string_view column) const;");
        w.Line(1, "[[nodiscard]] const std::string& FileName() const noexcept { return _fileName; }");
        w.Line();
        w.Line("private:");
        if (table.HasHook(lang, "onLoaded"))
        {
            w.Line(1, "// 사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).");
            w.Line(1, "void OnLoaded(const Core::CsvFile& file);");
            w.Line();
        }

        w.Line(1, "std::string _fileName;");
        w.Line(1, $"std::vector<{row}> _rows;     // csv 줄 순서");
        w.Line(1, "std::vector<size_t> _lines;   // _rows[i] 의 줄 번호");
        if (lang.SpecType is { } specType)
        {
            w.Line(1, $"std::vector<{specType}> _specs;   // 사람 코드가 채운다");
        }

        w.Line("};");
    }

    private static void CppGameDataClass(Writer w, List<TableInfo> tables)
    {
        Comment(w, 0, """
            데이터 테이블 모음(전역 하나, Shared/Schema/game-data.yml 의 표마다 멤버 하나). 쓰는 곳은 GetGameData().Get<행 타입>(id) / GetAll<행 타입>() --
            읽기 전용 const 행, 없으면 nullptr. 행 타입 하나 = 표 하나(공개 타입 spec 과 csv 행 둘 다 찾을 수 있다), 없는 표는 컴파일 오류.
            Load: 표마다 Load(형식·범위·키 겹침 + OnLoaded) → ref 검사(열의 ref) → PostLoad(사람 코드, Data/PostLoad.cpp) → 전역에 둔다.
            틀리면 파일:줄과 함께 던지고 전역은 그대로다. 서버 스레드가 뜨기 전에 다 읽으므로 잠금 없이 여러 스레드가 읽는다.
            """);
        w.Line("class GameData final");
        w.Line("{");
        w.Line("public:");
        w.Line(1, $"// dataDir 의 {string.Join("·", tables.Select(t => t.Def.Csv))} 를 읽어 전역에 둔다. 이미 있으면 바꾼다(테스트).");
        w.Line(1, "// **존이 살아 있는 동안 다시 부르지 않는다** -- 이전 표가 사라져 존이 든 행 주소가 무효가 된다(Unload 와 같다).");
        w.Line(1, "static void Load(const std::string& dataDir);");
        foreach (var table in tables.Where(t => t.Def.TestDefault is not null))
        {
            var test = table.Def.TestDefault!.Value;
            w.Line();
            Comment(w, 1, test.Doc);
            w.Line(1, $"static constexpr std::string_view k{test.Name} = {CppString(test.Text)};");
        }

        w.Line();
        w.Line(1, "// 파일 없이 문자열 표로(테스트). 이름은 오류 문구용 csv 파일 이름.");
        var parameters = tables.Select(t => $"const std::string_view {t.Camel}Csv"
                + (t.Def.TestDefault is { } d ? $" = k{d.Name}" : "")).ToList();
        w.Line(1, $"static void LoadFromText({string.Join(", ", parameters)});");
        w.Line();
        w.Line(1, "// 전역을 비운다(테스트). 행 주소를 든 존이 남아 있으면 부르지 않는다.");
        w.Line(1, "static void Unload() noexcept;");
        w.Line();
        w.Line(1, "[[nodiscard]] static bool IsLoaded() noexcept;");
        w.Line();
        w.Line(1, "template <typename TRow>");
        w.Line(1, "[[nodiscard]] const TRow* Get(const typename TRow::Key id) const noexcept");
        w.Line(1, "{");
        var isFirst = true;
        foreach (var table in tables)
        {
            var lang = Cpp(table);
            if (lang.SpecType is { } spec)
            {
                Branch(spec, $"return {CppMember(table)}.Find(id);");
                if (table.Key is not null)
                {
                    Branch(lang.Row, $"return {CppMember(table)}.FindRow(id);");
                }
            }
            else
            {
                Branch(lang.Row, $"return {CppMember(table)}.Find(id);");
            }
        }

        BranchEnd();
        w.Line(1, "}");
        w.Line();
        w.Line(1, "template <typename TRow>");
        w.Line(1, "[[nodiscard]] std::span<const TRow> GetAll() const noexcept");
        w.Line(1, "{");
        isFirst = true;
        foreach (var table in tables)
        {
            var lang = Cpp(table);
            Branch(CppPublic(table), $"return {CppMember(table)}.All();");
            if (lang.SpecType is not null)
            {
                Branch(lang.Row, $"return {CppMember(table)}.Rows();");
            }
        }

        BranchEnd();
        w.Line(1, "}");
        w.Line();
        w.Line(1, "// 표끼리 주소를 들고 있어(스폰 -> 몬스터 행) 옮기거나 복사하지 않는다.");
        w.Line(1, "GameData(const GameData&) = delete;");
        w.Line(1, "GameData& operator=(const GameData&) = delete;");
        w.Line(1, "GameData(GameData&&) = delete;");
        w.Line(1, "GameData& operator=(GameData&&) = delete;");
        w.Line(1, "~GameData() = default;");
        w.Line();
        w.Line("private:");
        w.Line(1, "GameData() = default;");
        w.Line();
        w.Line(1, $"static void Install({string.Join(", ", tables.Select(t => $"const Core::CsvFile& {t.Camel}"))});");
        w.Line();
        w.Line(1, "// 열의 ref(다른 표의 키에 있어야 한다). PostLoad 전에 본다.");
        w.Line(1, "void CheckRefs() const;");
        w.Line();
        w.Line(1, "// 사람 코드(Data/PostLoad.cpp): 표의 PostLoad 를 다른 표가 기대는 순서대로 부른다.");
        w.Line(1, "void PostLoad();");
        w.Line();
        foreach (var table in tables)
        {
            w.Line(1, $"{table.Def.Table} {CppMember(table)};");
        }

        w.Line("};");
        w.Line();
        w.Line("// 전역 GameData. GameData::Load 전에 부르면 던진다(그래서 참조).");
        w.Line("[[nodiscard]] const GameData& GetGameData();");
        return;

        void Branch(string type, string body)
        {
            w.Line(2, $"{(isFirst ? "if" : "else if")} constexpr (std::is_same_v<TRow, {type}>)");
            w.Line(2, "{");
            w.Line(Indent3, body);
            w.Line(2, "}");
            isFirst = false;
        }

        void BranchEnd()
        {
            w.Line(2, "else");
            w.Line(2, "{");
            w.Line(Indent3,
                "static_assert(sizeof(TRow) == 0, \"GameData 에 없는 표다(Shared/Schema/game-data.yml 에 표를 더한다)\");");
            w.Line(2, "}");
        }
    }

    public static string CppSource(DataModel model, SchemaFile file)
    {
        var tables = model.Tables.Where(t => t.Def.Cpp is not null).ToList();
        var w = new Writer();
        w.Raw(Header(file));
        w.Line("#include \"pch.h\"");
        w.Line("#include \"Data/Gen/GameData.h\"");
        w.Line();
        w.Line("#include \"Server/Core/Src/Base/CoreException.h\"");
        w.Line("#include \"Server/Core/Src/Base/CsvFile.h\"");
        w.Line();
        w.Line("namespace");
        w.Line("{");
        w.Line(1, "[[noreturn]] void Fail(std::string message)");
        w.Line(1, "{");
        w.Line(2, "throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));");
        w.Line(1, "}");
        if (tables.Any(t => t.Columns.Any(c => c.IsInCpp && c.Def.IsOptional)))
        {
            w.Line();
            w.Line(1, "// 선택 열: 열이 없거나 칸이 비었으면 빈 글자.");
            w.Line(1,
                "[[nodiscard]] std::string_view OptionalText(const Core::CsvFile& file, const Core::CsvFile::Row& " +
                "line, const std::string_view column)");
            w.Line(1, "{");
            w.Line(2, "return file.HasColumn(column) ? line.Text(column) : std::string_view{};");
            w.Line(1, "}");
        }

        foreach (var table in tables)
        {
            foreach (var col in table.Columns.Where(c => c.IsInCpp && c.Kind is ColumnKind.Enum or ColumnKind.List))
            {
                w.Line();
                CppReader(w, table, col);
            }
        }

        w.Line();
        w.Line(1, "std::unique_ptr<const GameData> s_instance;");
        w.Line("}");
        foreach (var table in tables)
        {
            w.Line();
            CppTableBody(w, table);
        }

        w.Line();
        CppGameDataBody(w, tables);
        return w.ToString();
    }

    private static string ReaderName(TableInfo table, ColumnInfo col) =>
        $"Read{DataModel.Pascal(table.Name)}{DataModel.Pascal(col.Name)}";

    // 열거형·목록 열의 읽기 함수(오류 문구가 길어 따로 둔다).
    private static void CppReader(Writer w, TableInfo table, ColumnInfo col)
    {
        var name = ReaderName(table, col);
        var column = CppString(col.Name);
        if (col.Kind == ColumnKind.Enum && col.Names != EnumNames.Number)
        {
            var values = EnumTexts(col, isCs: false);
            var type = CppType(col, shouldWrapOptional: false);
            w.Line(1, $"// {table.Def.Csv} {col.Name}: {string.Join("·", values.Select(v => v.Text))}");
            w.Line(1, $"[[nodiscard]] {type} {name}(const Core::CsvFile::Row& line)");
            w.Line(1, "{");
            w.Line(2, $"const auto text = line.Text({column});");
            foreach (var (text, value) in values)
            {
                w.Line(2, $"if (text == {CppString(text)}) {{ return {type}::{value}; }}");
            }

            w.Line(2,
                $"Fail(std::format(\"{{}} 모르는 {Fmt(col.Label)}: " +
                $"'{{}}'({Fmt(string.Join("·", values.Select(v => v.Text)))})\", line.Where({column}), text));");
            w.Line(1, "}");
            return;
        }

        if (col.Kind == ColumnKind.Enum)
        {
            var type = CppType(col, shouldWrapOptional: false);
            w.Line(1, $"// {table.Def.Csv} {col.Name}: 숫자({col.Enum!.Name} 값)");
            w.Line(1, $"[[nodiscard]] {type} {name}(const Core::CsvFile::Row& line)");
            w.Line(1, "{");
            w.Line(2, $"const auto value = line.Int({column}, {CppIntBound(col.Min!)}, {CppIntBound(col.Max!)});");
            w.Line(2, "switch (value)");
            w.Line(2, "{");
            foreach (var value in col.Enum.Values.Where(v => v.Value >= col.Min!.Value && v.Value <= col.Max!.Value)
                .Select(v => v.Value))
            {
                w.Line(2, $"case {value}:");
            }

            w.Line(Indent3, $"return static_cast<{type}>(value);");
            w.Line(2, "default:");
            w.Line(Indent3,
                $"Fail(std::format(\"{{}} 코드에 없는 {Fmt(col.Label)} {{}}(Common::{col.Enum.Name} 에 먼저 더한다)\", " +
                $"line.Where({column}), value));");
            w.Line(2, "}");
            w.Line(1, "}");
            return;
        }

        var item = col.Item!;
        var itemType = CppType(item);
        var word = item.Kind == ColumnKind.Id ? $"{col.Label} id" : $"{col.Label} 값";
        w.Line(1, $"// {table.Def.Csv} {col.Name}: | 로 구분한 목록");
        w.Line(1, $"[[nodiscard]] std::vector<{itemType}> {name}(const Core::CsvFile::Row& line)");
        w.Line(1, "{");
        w.Line(2, $"std::vector<{itemType}> items;");
        w.Line(2, $"for (const auto part : line.Text({column}) | std::views::split('|'))");
        w.Line(2, "{");
        w.Line(Indent3, "const std::string_view text(part.begin(), part.end());");
        w.Line(Indent3, "int64_t value = 0;");
        w.Line(Indent3, "const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);");
        w.Line(Indent3,
            $"if (error != std::errc{{}} || end != text.data() + text.size() || value < {CppIntBound(item.Min!)} || " +
            $"value > {CppIntBound(item.Max!)})");
        w.Line(Indent3, "{");
        w.Line(Indent4,
            $"Fail(std::format(\"{{}} {Fmt(word)} 가 아니다: '{{}}'({{}}~{{}} 를 | 로 구분)\", line.Where({column}), text, " +
            $"{CppIntBound(item.Min!)}, {CppIntBound(item.Max!)}));");
        w.Line(Indent3, "}");
        w.Line(Indent3, $"const {itemType} item{{static_cast<{item.Prim!.Cpp}>(value)}};");
        if (col.Def.IsUnique)
        {
            w.Line(Indent3, "if (std::ranges::contains(items, item))");
            w.Line(Indent3, "{");
            w.Line(Indent4,
                $"Fail(std::format(\"{{}} {Fmt(col.Label)} {{}} 가 두 번 있다\", line.Where({column}), value));");
            w.Line(Indent3, "}");
        }

        w.Line(Indent3, "items.push_back(item);");
        w.Line(2, "}");
        w.Line(2,
            $"if (std::cmp_less(items.size(), {CppIntBound(col.MinCount!)}) || std::cmp_greater(items.size(), " +
            $"{CppIntBound(col.MaxCount!)}))");
        w.Line(2, "{");
        w.Line(Indent3,
            $"Fail(std::format(\"{{}} {Fmt(Josa(col.Label, "은", "는"))} {{}}~{{}}개다: {{}}개\", line.Where({column}), " +
            $"{CppIntBound(col.MinCount!)}, {CppIntBound(col.MaxCount!)}, items.size()));");
        w.Line(2, "}");
        w.Line(2, "return items;");
        w.Line(1, "}");
    }

    private static void CppTableBody(Writer w, TableInfo table)
    {
        var lang = Cpp(table);
        var cls = table.Def.Table;
        var cols = table.Columns.Where(c => c.IsInCpp).ToList();
        w.Line($"void {cls}::Load(const Core::CsvFile& file)");
        w.Line("{");
        w.Line(1, "_fileName = file.Name();");
        foreach (var col in cols.Where(c => c.With is not null && string.CompareOrdinal(c.Name, c.With!.Name) < 0))
        {
            w.Line(1, $"if (file.HasColumn({CppString(col.Name)}) != file.HasColumn({CppString(col.With!.Name)}))");
            w.Line(1, "{");
            w.Line(2,
                $"Fail(std::format(\"{{}} {Fmt(col.Label)} 열은 {Fmt(col.Name)}·{Fmt(col.With.Name)} 를 같이 둔다(하나만 " +
                $"있다)\", file.Name()));");
            w.Line(1, "}");
        }

        w.Line(1, "_rows.reserve(file.Rows().size());");
        w.Line(1, "_lines.reserve(file.Rows().size());");
        w.Line(1, "for (const auto& line : file.Rows())");
        w.Line(1, "{");
        w.Line(2, $"{lang.Row} row{{}};");
        foreach (var col in cols)
        {
            w.Line(2, $"row.{col.CppField} = {CppValue(table, col)};");
        }

        if (table.Key is { } key)
        {
            w.Line(2, $"if (FindRow(row.{key.CppField}) != nullptr)");
            w.Line(2, "{");
            w.Line(Indent3,
                $"Fail(std::format(\"{{}} {Fmt(table.KeyDup).Replace("{{}}", "{}")}\", " +
                $"line.Where({CppString(key.Name)}), {CppFormatValue(key, $"row.{key.CppField}")}));");
            w.Line(2, "}");
        }

        w.Line(2, "_rows.push_back(std::move(row));");
        w.Line(2, "_lines.push_back(line.Line());");
        w.Line(1, "}");
        if (table.HasHook(lang, "onLoaded"))
        {
            w.Line(1, "OnLoaded(file);");
        }

        w.Line("}");
        if (table.Key is { } k)
        {
            w.Line();
            w.Line($"const {lang.Row}* {cls}::FindRow(const {lang.Row}::Key key) const noexcept");
            w.Line("{");
            w.Line(1, $"const auto found = std::ranges::find(_rows, key, &{lang.Row}::{k.CppField});");
            w.Line(1, "return found != _rows.end() ? &*found : nullptr;");
            w.Line("}");
        }

        if (lang.SpecType is { } spec)
        {
            w.Line();
            w.Line($"const {spec}* {cls}::Find(const {spec}::Key key) const noexcept");
            w.Line("{");
            w.Line(1, $"const auto found = std::ranges::find(_specs, key, &{spec}::{lang.SpecKey});");
            w.Line(1, "return found != _specs.end() ? &*found : nullptr;");
            w.Line("}");
        }

        w.Line();
        w.Line($"std::string {cls}::Where(const size_t index, const std::string_view column) const");
        w.Line("{");
        w.Line(1, "return std::format(\"{}:{} {}\", _fileName, _lines[index], column);");
        w.Line("}");
    }

    // 열 하나를 읽는 식(line = 줄, file = 표). 선택 열·기본값·빈 칸 처리까지.
    private static string CppValue(TableInfo table, ColumnInfo col)
    {
        var column = CppString(col.Name);
        var parse = CppParse(table, col);
        if (col.Def.IsOptional)
        {
            var type = CppType(col);
            var empty = col.With is { } with
                ? $"OptionalText(file, line, {column}).empty() && OptionalText(file, line, " +
                $"{CppString(with.Name)}).empty()"
                : $"OptionalText(file, line, {column}).empty()";
            return $"{empty} ? {type}{{}} : {type}{{{parse}}}";
        }

        var value = parse;
        if (col.Empty is { } emptyValue)
        {
            value = $"line.Text({column}).empty() ? {CppLiteral(col, emptyValue)} : {value}";
        }

        if (col.Default is { } defaultValue)
        {
            value = $"!file.HasColumn({column}) ? {CppLiteral(col, defaultValue)} : {value}";
        }

        return value;
    }

    private static string CppParse(TableInfo table, ColumnInfo col)
    {
        var column = CppString(col.Name);
        return col.Kind switch
        {
            ColumnKind.Int =>
                $"static_cast<{col.Prim!.Cpp}>(line.Int({column}, {CppIntBound(col.Min!)}, {CppIntBound(col.Max!)}))",
            ColumnKind.Float => $"line.Float({column}, {CppFloatBound(col.Min!)}, {CppFloatBound(col.Max!)})",
            ColumnKind.Id => $"Common::{col.Id!.Name}{{static_cast<{col.Prim!.Cpp}>(line.Int({column}, " +
                $"{CppIntBound(col.Min!)}, {CppIntBound(col.Max!)}))}}",
            ColumnKind.String => $"std::string(line.Text({column}))",
            _ => $"{ReaderName(table, col)}(line)",
        };
    }

    private static string CppLiteral(ColumnInfo col, string value) => col.Kind switch
    {
        ColumnKind.Int => IntText(Int64.Parse(value, CultureInfo.InvariantCulture), isCpp: true),
        ColumnKind.Float => FloatText(value),
        ColumnKind.Id => $"Common::{col.Id!.Name}{{static_cast<{col.Prim!.Cpp}>(" +
            $"{IntText(Int64.Parse(value, CultureInfo.InvariantCulture), isCpp: true)})}}",
        ColumnKind.Enum => $"Common::{col.Enum!.Name}::{value}",
        _ => $"std::string{{{CppString(value)}}}",
    };

    private static string CppFormatValue(ColumnInfo col, string expr) => col.Kind switch
    {
        ColumnKind.Id => $"{expr}.Value()",
        ColumnKind.Enum => $"std::to_underlying({expr})",
        _ => expr,
    };

    private static string CppIntBound(Bound bound) => bound.Const is { } c
        ? $"static_cast<int64_t>(Common::{c.CppName})"
        : IntText((Int64)bound.Value, isCpp: true);

    private static string CppFloatBound(Bound bound) =>
        bound.Const is { } c ? $"Common::{c.CppName}" : FloatText(bound.Text);

    private static void CppGameDataBody(Writer w, List<TableInfo> tables)
    {
        w.Line("void GameData::Load(const std::string& dataDir)");
        w.Line("{");
        w.Line(1,
            "const auto path = [&dataDir](const std::string_view file) { return (std::filesystem::path(dataDir) / " +
            "file).string(); };");
        w.Line(1,
            $"Install({string.Join(", ", tables.Select(t => $"Core::CsvFile::Load(path({CppString(t.Def.Csv)}))"))});");
        w.Line("}");
        w.Line();
        w.Line($"void GameData::LoadFromText(" +
            $"{string.Join(", ", tables.Select(t => $"const std::string_view {t.Camel}Csv"))})");
        w.Line("{");
        var parses = tables.Select(t => $"Core::CsvFile::Parse({t.Camel}Csv, {CppString(t.Def.Csv)})");
        w.Line(1, $"Install({string.Join(", ", parses)});");
        w.Line("}");
        w.Line();
        w.Line($"void GameData::Install({string.Join(", ", tables.Select(t => $"const Core::CsvFile& {t.Camel}"))})");
        w.Line("{");
        w.Line(1, "// 다 만든 뒤에만 전역에 둔다 -- 중간에 던지면 전역은 그대로다.");
        w.Line(1, "std::unique_ptr<GameData> data(new GameData());");
        foreach (var table in tables)
        {
            w.Line(1, $"data->{CppMember(table)}.Load({table.Camel});");
        }

        w.Line(1, "data->CheckRefs();");
        w.Line(1, "data->PostLoad();");
        w.Line(1, "s_instance = std::move(data);");
        w.Line("}");
        w.Line();
        w.Line("void GameData::CheckRefs() const");
        w.Line("{");
        var hasAny = false;
        foreach (var table in tables)
        {
            var refs = table.Columns.Where(c => c.IsInCpp && c.Ref is not null).ToList();
            if (refs.Count == 0)
            {
                continue;
            }

            if (hasAny)
            {
                w.Line();
            }

            hasAny = true;
            var member = CppMember(table);
            w.Line(1, $"for (size_t index = 0; index < {member}.Rows().size(); ++index)");
            w.Line(1, "{");
            w.Line(2, $"const auto& row = {member}.Rows()[index];");
            foreach (var col in refs)
            {
                var target = col.Ref!;
                var message = $"Fail(std::format(\"{{}} {Fmt(target.Def.Csv)} 에 없는 {Fmt(target.RefNoun)} {{}}\", " +
                    $"{member}.Where(index, {CppString(col.Name)}), {{0}}));";
                if (col.Kind == ColumnKind.List)
                {
                    w.Line(2, $"for (const auto item : row.{col.CppField})");
                    w.Line(2, "{");
                    w.Line(Indent3, $"if ({CppMember(target)}.FindRow(item) == nullptr)");
                    w.Line(Indent3, "{");
                    w.Line(Indent4, message.Replace("{0}", CppFormatValue(col.Item!, "item")));
                    w.Line(Indent3, "}");
                    w.Line(2, "}");
                    continue;
                }

                var value = col.Def.IsOptional ? $"*row.{col.CppField}" : $"row.{col.CppField}";
                var conditions = new List<string>();
                if (col.Def.IsOptional)
                {
                    conditions.Add($"row.{col.CppField}.has_value()");
                }

                conditions.Add($"{CppMember(target)}.FindRow({value}) == nullptr");
                w.Line(2, $"if ({string.Join(" && ", conditions)})");
                w.Line(2, "{");
                w.Line(Indent3, message.Replace("{0}", CppFormatValue(col, value)));
                w.Line(2, "}");
            }

            w.Line(1, "}");
        }

        w.Line("}");
        w.Line();
        w.Line("void GameData::Unload() noexcept");
        w.Line("{");
        w.Line(1, "s_instance.reset();");
        w.Line("}");
        w.Line();
        w.Line("bool GameData::IsLoaded() noexcept");
        w.Line("{");
        w.Line(1, "return s_instance != nullptr;");
        w.Line("}");
        w.Line();
        w.Line("const GameData& GetGameData()");
        w.Line("{");
        w.Line(1, "if (!s_instance)");
        w.Line(1, "{");
        w.Line(2,
            "throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, \"GameData::Load 전에 GetGameData 를 " +
            "불렀다\");");
        w.Line(1, "}");
        w.Line(1, "return *s_instance;");
        w.Line("}");
    }

    // ================= C# =================

    private static string CsType(ColumnInfo col, bool shouldWrapOptional = true)
    {
        var type = col.Kind switch
        {
            ColumnKind.Int or ColumnKind.Id => col.Prim!.Cs,
            ColumnKind.Float => "float",
            ColumnKind.String => "string",
            ColumnKind.Enum => col.Enum!.CsName!,
            _ => $"IReadOnlyList<{CsType(col.Item!)}>",
        };
        return shouldWrapOptional && col.Def.IsOptional ? type + "?" : type;
    }

    private static TableLangDef Cs(TableInfo table) => table.Def.Cs!;

    private static string CsPublic(TableInfo table) => Cs(table).SpecType ?? Cs(table).Row;

    public static string CsFile(DataModel model, SchemaFile file)
    {
        var tables = model.Tables.Where(t => t.Def.Cs is not null).ToList();
        var w = new Writer();
        w.Raw(Header(file));
        w.Line("using System.Globalization;");
        w.Line();
        w.Line("namespace GameClient.Net;");
        foreach (var table in tables)
        {
            w.Line();
            CsRow(w, table);
            w.Line();
            CsTableClass(w, table);
        }

        w.Line();
        CsGameData(w, tables);
        return w.ToString();
    }

    private static void CsRow(Writer w, TableInfo table)
    {
        var lang = Cs(table);
        var dot = lang.Row.IndexOf('.');
        var indent = 0;
        if (dot >= 0)
        {
            w.Line($"public static partial class {lang.Row[..dot]}");
            w.Line("{");
            indent = 1;
        }

        var name = dot >= 0 ? lang.Row[(dot + 1)..] : lang.Row;
        var cols = table.Columns.Where(c => c.IsInCs).ToList();
        CsDoc(w, indent,
            $"{table.Def.Csv} 한 줄(csv 그대로, 읽기 " +
            $"전용).{(lang.SpecType is { } spec ? $" 쓰는 곳은 공개 타입 {spec}(사람 코드가 이 행으로 만든다)." : "")}");
        foreach (var col in cols)
        {
            w.Line(indent, $"/// <param name=\"{col.CsField}\">{EscapeXml(OneLine(ColumnDoc(col)))}</param>");
        }

        w.Line(indent, $"public readonly partial record struct {name}(");
        for (var i = 0; i < cols.Count; i++)
        {
            w.Line(indent + 1, $"{CsType(cols[i])} {cols[i].CsField}{(i + 1 < cols.Count ? "," : $") : IDataRow")}");
        }

        w.Line(indent, "{");
        w.Line(indent + 1, $"uint IDataRow.Key => (uint){table.Key!.CsField};");
        w.Line(indent, "}");
        if (dot >= 0)
        {
            w.Line("}");
        }
    }

    private static void CsTableClass(Writer w, TableInfo table)
    {
        var lang = Cs(table);
        var row = lang.Row;
        var key = table.Key!;
        var cls = table.Def.Table;
        CsDoc(w, 0, $"Shared/Data/{table.Def.Csv}.{(table.Def.Doc is { } doc ? NewLine + doc : "")}");
        w.Line($"public sealed partial class {cls}");
        w.Line("{");
        w.Line(1, $"private readonly List<{row}> _rows = [];");
        w.Line(1, "private readonly List<int> _lines = [];");
        w.Line(1, $"private readonly Dictionary<uint, {row}> _byKey = [];");
        if (lang.SpecType is { } spec)
        {
            w.Line(1, $"private readonly List<{spec}> _specs = [];");
            w.Line(1, $"private readonly Dictionary<uint, {spec}> _specByKey = [];");
        }

        w.Line();
        w.Line(1, $"private {cls}(string name)");
        w.Line(1, "{");
        w.Line(2, "Name = name;");
        w.Line(1, "}");
        w.Line();
        w.Line(1, "/// <summary>파일 이름(오류 문구용).</summary>");
        w.Line(1, "public string Name { get; }");
        w.Line();
        if (lang.SpecType is { } specType)
        {
            w.Line(1,
                $"/// <summary>공개 타입 {specType}(사람 코드가 OnLoaded 에서 <see cref=\"AddSpec\"/>으로 채운다), 채운 순서.</summary>");
            w.Line(1, $"public IReadOnlyList<{specType}> All => _specs;");
            w.Line();
            w.Line(1, "/// <summary>key → 공개 타입. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>");
            w.Line(1, $"public IReadOnlyDictionary<uint, {specType}> Rows => _specByKey;");
            w.Line();
            w.Line(1, "/// <summary>key → csv 행.</summary>");
            w.Line(1, $"public IReadOnlyDictionary<uint, {row}> RowsByKey => _byKey;");
            w.Line();
            w.Line(1, $"public {specType}? Find(uint key) => _specByKey.TryGetValue(key, out var spec) ? spec : null;");
            w.Line();
            w.Line(1, $"public {row}? FindRow(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;");
        }
        else
        {
            w.Line(1, "/// <summary>행(csv 줄 순서).</summary>");
            w.Line(1, $"public IReadOnlyList<{row}> All => _rows;");
            w.Line();
            w.Line(1, "/// <summary>key → 행. <c>GameData</c>가 <c>Get&lt;T&gt;</c>으로 내준다.</summary>");
            w.Line(1, $"public IReadOnlyDictionary<uint, {row}> Rows => _byKey;");
            w.Line();
            w.Line(1, $"public {row}? Find(uint key) => _byKey.TryGetValue(key, out var row) ? row : null;");
        }

        w.Line();
        w.Line(1, $"/// <summary>\"{table.Def.Csv}:3 열\" -- csv 행 index 의 위치(사람 코드의 오류 문구 앞에 붙인다).</summary>");
        w.Line(1, "public string Where(int index, string column) => $\"{Name}:{_lines[index]} {column}\";");
        w.Line();
        w.Line(1,
            $"/// <summary>줄마다 형식·범위·열거형·목록·선택 열, 키 겹침" +
            $"{(table.HasHook(lang, "onLoaded") ? " → OnLoaded(사람 코드)" : "")}. " +
            $"틀리면 \"파일:줄 열\" 과 함께 던진다.</summary>");
        w.Line(1, $"public static {cls} Load(CsvTable table)");
        w.Line(1, "{");
        w.Line(2, $"var result = new {cls}(table.Name);");
        var cols = table.Columns.Where(c => c.IsInCs).ToList();
        foreach (var col in cols.Where(c => c.With is not null && string.CompareOrdinal(c.Name, c.With!.Name) < 0))
        {
            w.Line(2, $"if (table.HasColumn({CsString(col.Name)}) != table.HasColumn({CsString(col.With!.Name)}))");
            w.Line(2, "{");
            w.Line(Indent3,
                $"throw new InvalidDataException($\"{{table.Name}} {CsInterp(col.Label)} 열은 " +
                $"{CsInterp(col.Name)}·{CsInterp(col.With.Name)} 를 같이 둔다(하나만 있다)\");");
            w.Line(2, "}");
            w.Line();
        }

        w.Line(2, "foreach (var line in table.Rows)");
        w.Line(2, "{");
        w.Line(Indent3, $"var row = new {row}(");
        for (var i = 0; i < cols.Count; i++)
        {
            w.Line(Indent4, $"{CsValue(table, cols[i])}{(i + 1 < cols.Count ? "," : ");")}");
        }

        w.Line(Indent3, $"if (!result._byKey.TryAdd((uint)row.{key.CsField}, row))");
        w.Line(Indent3, "{");
        var dup = CsInterp(table.KeyDup).Replace("{{}}", "{" + CsFormatValue(key, $"row.{key.CsField}") + "}");
        w.Line(Indent4, $"throw new InvalidDataException($\"{{line.Where({CsString(key.Name)})}} {dup}\");");
        w.Line(Indent3, "}");
        w.Line();
        w.Line(Indent3, "result._rows.Add(row);");
        w.Line(Indent3, "result._lines.Add(line.Line);");
        w.Line(2, "}");
        w.Line();
        if (table.HasHook(lang, "onLoaded"))
        {
            w.Line(2, "result.OnLoaded(table);");
        }

        w.Line(2, "return result;");
        w.Line(1, "}");
        if (table.HasHook(lang, "onLoaded"))
        {
            w.Line();
            w.Line(1, "/// <summary>사람 코드: Load 끝(표 안 특수 검사, 공개 타입 만들기).</summary>");
            w.Line(1, "private partial void OnLoaded(CsvTable table);");
        }

        if (lang.SpecType is { } added)
        {
            w.Line();
            w.Line(1, "/// <summary>사람 코드가 공개 타입을 채운다(key 는 IDataRow.Key).</summary>");
            w.Line(1, $"private void AddSpec({added} spec)");
            w.Line(1, "{");
            w.Line(2, "_specs.Add(spec);");
            w.Line(2, "_specByKey[((IDataRow)spec).Key] = spec;");
            w.Line(1, "}");
        }
        else
        {
            w.Line();
            w.Line(1, "/// <summary>사람 코드(PostLoad)가 파생 값을 채운 행으로 바꾼다(같은 key).</summary>");
            w.Line(1, $"private void Replace(int index, {row} row)");
            w.Line(1, "{");
            w.Line(2, "_rows[index] = row;");
            w.Line(2, $"_byKey[(uint)row.{key.CsField}] = row;");
            w.Line(1, "}");
        }

        foreach (var col in cols.Where(c => c.Kind is ColumnKind.Enum or ColumnKind.List))
        {
            w.Line();
            CsReader(w, table, col);
        }

        w.Line("}");
    }

    private static string CsValue(TableInfo table, ColumnInfo col)
    {
        var column = CsString(col.Name);
        var parse = CsParse(table, col);
        if (col.Def.IsOptional)
        {
            var has = $"(table.HasColumn({column}) && line.Text({column}).Length > 0)";
            if (col.With is { } with)
            {
                has += $" || (table.HasColumn({CsString(with.Name)}) && line.Text({CsString(with.Name)}).Length > 0)";
            }

            return $"{has} ? ({CsType(col)}){parse} : null";
        }

        var value = parse;
        if (col.Empty is { } emptyValue)
        {
            value = $"line.Text({column}).Length == 0 ? {CsLiteral(col, emptyValue)} : {value}";
        }

        if (col.Default is { } defaultValue)
        {
            value = $"!table.HasColumn({column}) ? {CsLiteral(col, defaultValue)} : {value}";
        }

        return value;
    }

    private static string CsParse(TableInfo table, ColumnInfo col)
    {
        var column = CsString(col.Name);
        return col.Kind switch
        {
            ColumnKind.Int or ColumnKind.Id => (col.Prim!.Cs == "int" ? "" : $"({col.Prim.Cs})")
                + $"line.Int({column}, {CsBound(col.Min!, false)}, {CsBound(col.Max!, false)})",
            ColumnKind.Float => $"line.Float({column}, {CsBound(col.Min!, true)}, {CsBound(col.Max!, true)})",
            ColumnKind.String => $"line.Text({column})",
            _ => $"{ReaderName(table, col)}(line)",
        };
    }

    private static string CsLiteral(ColumnInfo col, string value) => col.Kind switch
    {
        ColumnKind.Int or ColumnKind.Id => (col.Prim!.Cs == "int" ? "" : $"({col.Prim.Cs})") + value,
        ColumnKind.Float => FloatText(value),
        ColumnKind.Enum => $"{col.Enum!.CsName}.{value}",
        _ => CsString(value),
    };

    private static string CsFormatValue(ColumnInfo col, string expr) =>
        col.Kind == ColumnKind.Enum ? $"(int){expr}" : expr;

    // C# 보간 문자열 안 범위: 숫자는 글자 그대로, 상수는 {상수}.
    private static string InterpBound(Bound bound) => bound.Const is { } c ? "{" + c.CsQualified + "}" : bound.Text;

    private static string CsBound(Bound bound, bool isFloat) => bound.Const is { } c
        ? c.CsQualified
        : isFloat ? FloatText(bound.Text) : IntText((Int64)bound.Value, isCpp: false);

    private static void CsReader(Writer w, TableInfo table, ColumnInfo col)
    {
        var name = ReaderName(table, col);
        var column = CsString(col.Name);
        if (col.Kind == ColumnKind.Enum && col.Names != EnumNames.Number)
        {
            var values = EnumTexts(col, isCs: true);
            var type = CsType(col, shouldWrapOptional: false);
            var list = string.Join("·", values.Select(v => v.Text));
            w.Line(1, $"// {col.Name}: {list}");
            w.Line(1, $"private static {type} {name}(CsvTable.Row line) => line.Text({column}) switch");
            w.Line(1, "{");
            foreach (var (text, value) in values)
            {
                w.Line(2, $"{CsString(text)} => {type}.{value},");
            }

            w.Line(2,
                $"var text => throw new InvalidDataException($\"{{line.Where({column})}} 모르는 {CsInterp(col.Label)}: " +
                $"'{{text}}'({CsInterp(list)})\"),");
            w.Line(1, "};");
            return;
        }

        if (col.Kind == ColumnKind.Enum)
        {
            var type = CsType(col, shouldWrapOptional: false);
            var values = col.Enum!.Values.Where(v => v.IsInCs && v.Value >= col.Min!.Value && v.Value <= col.Max!.Value)
                .Select(v => v.Value).ToList();
            w.Line(1, $"// {col.Name}: 숫자({col.Enum.Name} 값)");
            w.Line(1, $"private static {type} {name}(CsvTable.Row line)");
            w.Line(1, "{");
            w.Line(2, $"var value = line.Int({column}, {CsBound(col.Min!, false)}, {CsBound(col.Max!, false)});");
            w.Line(2, $"return value is {string.Join(" or ", values)}");
            w.Line(Indent3, $"? ({type})value");
            w.Line(Indent3,
                $": throw new InvalidDataException($\"{{line.Where({column})}} 코드에 없는 {CsInterp(col.Label)} " +
                $"{{value}}({col.Enum.CsName} 에 먼저 더한다)\");");
            w.Line(1, "}");
            return;
        }

        var item = col.Item!;
        var itemType = CsType(item);
        var word = item.Kind == ColumnKind.Id ? $"{col.Label} id" : $"{col.Label} 값";
        var min = CsBound(item.Min!, false);
        var max = CsBound(item.Max!, false);
        var minCount = CsBound(col.MinCount!, false);
        var maxCount = CsBound(col.MaxCount!, false);
        w.Line(1, $"// {col.Name}: | 로 구분한 목록");
        w.Line(1, $"private static IReadOnlyList<{itemType}> {name}(CsvTable.Row line)");
        w.Line(1, "{");
        w.Line(2, $"var items = new List<{itemType}>();");
        w.Line(2, $"foreach (var part in line.Text({column}).Split('|'))");
        w.Line(2, "{");
        w.Line(Indent3,
            $"if (!int.TryParse(part, NumberStyles.Integer, CultureInfo.InvariantCulture, out var value) || value < " +
            $"{min} || value > {max})");
        w.Line(Indent3, "{");
        w.Line(Indent4,
            $"throw new InvalidDataException($\"{{line.Where({column})}} {CsInterp(word)} 가 아니다: " +
            $"'{{part}}'({InterpBound(item.Min!)}~{InterpBound(item.Max!)} 를 | 로 구분)\");");
        w.Line(Indent3, "}");
        w.Line();
        w.Line(Indent3, $"var item = ({itemType})value;");
        if (col.Def.IsUnique)
        {
            w.Line(Indent3, "if (items.Contains(item))");
            w.Line(Indent3, "{");
            w.Line(Indent4,
                $"throw new InvalidDataException($\"{{line.Where({column})}} {CsInterp(col.Label)} {{value}} 가 두 번 " +
                $"있다\");");
            w.Line(Indent3, "}");
            w.Line();
        }

        w.Line(Indent3, "items.Add(item);");
        w.Line(2, "}");
        w.Line();
        w.Line(2, $"if (items.Count < {minCount} || items.Count > {maxCount})");
        w.Line(2, "{");
        w.Line(Indent3,
            $"throw new InvalidDataException($\"{{line.Where({column})}} {CsInterp(Josa(col.Label, "은", "는"))} " +
            $"{InterpBound(col.MinCount!)}~{InterpBound(col.MaxCount!)}개다: {{items.Count}}개\");");
        w.Line(2, "}");
        w.Line();
        w.Line(2, "return items;");
        w.Line(1, "}");
    }

    private static void CsGameData(Writer w, List<TableInfo> tables)
    {
        CsDoc(w, 0, """
            데이터 테이블 모음(전역 하나, Shared/Schema/game-data.yml 의 표마다 속성 하나). 쓰는 곳은 GameData.Instance.Get<행 타입>(id) / GetAll<행 타입>() --
            읽기 전용 행(record struct 값), 없으면 null. 행 타입 하나 = 표 하나(공개 타입 spec 과 csv 행 둘 다), 없는 표는 던진다.
            Load: 표마다 Load(형식·범위·키 겹침 + OnLoaded) → ref 검사 → PostLoad(사람 코드, Net/GameData.cs) → Verify(클라이언트만, 표 밖과 맞춰 보기)
            → 전역에 둔다. 틀리면 "파일:줄 열" 과 함께 InvalidDataException 을 던지고 전역은 그대로다. Godot 을 모르는 코드라 StressBot·ClientTests 도 같이 쓴다.
            """);
        w.Line("public sealed partial class GameData");
        w.Line("{");
        w.Line(1, "private static GameData? s_instance;");
        w.Line();
        w.Line(1, "private readonly Dictionary<Type, object> _tables = [];");
        w.Line();
        w.Line(1, $"private GameData({string.Join(", ", tables.Select(t => $"{t.Def.Table} {t.Camel}"))})");
        w.Line(1, "{");
        foreach (var table in tables)
        {
            w.Line(2, $"{table.Def.Table} = {table.Camel};");
        }

        w.Line(1, "}");
        w.Line();
        w.Line(1, "/// <summary>Load 전에 부르면 던진다(null 을 돌려주지 않는다).</summary>");
        w.Line(1,
            "public static GameData Instance => s_instance ?? throw new InvalidOperationException(\"GameData.Load 전에 " +
            "Instance 를 불렀다\");");
        w.Line();
        w.Line(1, "public static bool IsLoaded => s_instance is not null;");
        foreach (var table in tables)
        {
            w.Line();
            w.Line(1, $"/// <summary>{EscapeXml(table.Def.Csv)}.</summary>");
            w.Line(1, $"public {table.Def.Table} {table.Def.Table} {{ get; }}");
        }

        w.Line();
        w.Line(1,
            $"/// <summary>dataDir 의 {string.Join("·", tables.Select(t => t.Def.Csv))} 를 읽어 전역에 둔다. 틀리면 던지고 전역은 " +
            $"그대로다.</summary>");
        w.Line(1,
            "public static void Load(string dataDir) => s_instance = Read(file => " +
            "CsvTable.Load(Path.Combine(dataDir, file)));");
        w.Line();
        w.Line(1, "/// <summary>전역에 두지 않고 읽기만 한다(테스트). open = csv 파일 이름 → 표.</summary>");
        w.Line(1, "public static GameData Read(Func<string, CsvTable> open)");
        w.Line(1, "{");
        w.Line(2,
            $"var data = new " +
            $"GameData({string.Join(", ", tables.Select(t => $"{t.Def.Table}.Load(open({CsString(t.Def.Csv)}))"))});");
        w.Line(2, "data.CheckRefs();");
        w.Line(2, "data.PostLoad();");
        w.Line(2, "data.Verify();");
        foreach (var table in tables)
        {
            var lang = Cs(table);
            w.Line(2, $"data._tables[typeof({CsPublic(table)})] = data.{table.Def.Table}.Rows;");
            if (lang.SpecType is not null)
            {
                w.Line(2, $"data._tables[typeof({lang.Row})] = data.{table.Def.Table}.RowsByKey;");
            }
        }

        w.Line(2, "return data;");
        w.Line(1, "}");
        w.Line();
        w.Line(1, "public TRow? Get<TRow>(uint key)");
        w.Line(2, "where TRow : struct, IDataRow =>");
        w.Line(2, "Table<TRow>().TryGetValue(key, out var row) ? row : null;");
        w.Line();
        w.Line(1, "public IEnumerable<TRow> GetAll<TRow>()");
        w.Line(2, "where TRow : struct, IDataRow =>");
        w.Line(2, "Table<TRow>().Values;");
        w.Line();
        w.Line(1, "/// <summary>사람 코드(Net/GameData.cs): 표의 PostLoad 를 다른 표가 기대는 순서대로 부른다.</summary>");
        w.Line(1, "private partial void PostLoad();");
        w.Line();
        w.Line(1, "/// <summary>표 밖과 맞춰 보기(모델 파일 등). 클라이언트(Game/GameData.cs)만 구현하고, 봇·테스트에는 없다.</summary>");
        w.Line(1, "partial void Verify();");
        w.Line();
        w.Line(1, "// 열의 ref(다른 표의 키에 있어야 한다). PostLoad 전에 본다.");
        w.Line(1, "private void CheckRefs()");
        w.Line(1, "{");
        var hasAny = false;
        foreach (var table in tables)
        {
            var refs = table.Columns.Where(c => c.IsInCs && c.Ref is not null).ToList();
            if (refs.Count == 0)
            {
                continue;
            }

            if (hasAny)
            {
                w.Line();
            }

            hasAny = true;
            var source = table.Def.Table;
            var rowsExpr = Cs(table).SpecType is null ? $"{source}.All" : $"{source}.RowsByKey.Values.ToList()";
            w.Line(2, $"var {table.Camel}Rows = {rowsExpr};");
            w.Line(2, $"for (var index = 0; index < {table.Camel}Rows.Count; index++)");
            w.Line(2, "{");
            w.Line(Indent3, $"var row = {table.Camel}Rows[index];");
            foreach (var col in refs)
            {
                var target = col.Ref!;
                var message = $"throw new InvalidDataException($\"{{{source}.Where(index, {CsString(col.Name)})}} " +
                    $"{CsInterp(target.Def.Csv)} 에 없는 {CsInterp(target.RefNoun)} {{{{0}}}}\");";
                if (col.Kind == ColumnKind.List)
                {
                    w.Line(Indent3, $"foreach (var item in row.{col.CsField})");
                    w.Line(Indent3, "{");
                    w.Line(Indent4,
                        $"if ({target.Def.Table}.{(Cs(target).SpecType is null ? "Find" : "FindRow")}((uint)item) is " +
                        $"null)");
                    w.Line(Indent4, "{");
                    w.Line(Indent5, message.Replace("{{0}}", "{item}"));
                    w.Line(Indent4, "}");
                    w.Line(Indent3, "}");
                    continue;
                }

                var value = col.Def.IsOptional ? $"row.{col.CsField}.Value" : $"row.{col.CsField}";
                var conditions = new List<string>();
                if (col.Def.IsOptional)
                {
                    conditions.Add($"row.{col.CsField}.HasValue");
                }

                conditions.Add(
                    $"{target.Def.Table}.{(Cs(target).SpecType is null ? "Find" : "FindRow")}((uint){value}) is null");
                w.Line(Indent3, $"if ({string.Join(" && ", conditions)})");
                w.Line(Indent3, "{");
                w.Line(Indent4, message.Replace("{{0}}", "{" + CsFormatValue(col, value) + "}"));
                w.Line(Indent3, "}");
            }

            w.Line(2, "}");
        }

        w.Line(1, "}");
        w.Line();
        w.Line(1, "private IReadOnlyDictionary<uint, TRow> Table<TRow>()");
        w.Line(2, "where TRow : struct, IDataRow =>");
        w.Line(2, "_tables.TryGetValue(typeof(TRow), out var table)");
        w.Line(Indent3, "? (IReadOnlyDictionary<uint, TRow>)table");
        w.Line(Indent3, ": throw new InvalidOperationException($\"GameData 에 없는 표다: {typeof(TRow).Name}\");");
        w.Line("}");
    }

    // ================= 공통 =================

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
