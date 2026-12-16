namespace CodeGen;

public static partial class EmitterData
{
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
        CppGameDataLookups(w, tables);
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
    }

    private static void CppGameDataLookups(Writer w, List<TableInfo> tables)
    {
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
}
