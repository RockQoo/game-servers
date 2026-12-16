using System.Globalization;

namespace CodeGen;

public static partial class EmitterData
{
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
        var word = item.Kind == ColumnKind.Id ? $"{col.Label} id 가" : $"{col.Label} 값이";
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
            $"Fail(std::format(\"{{}} {Fmt(word)} 아니다: '{{}}'({{}}~{{}} 를 | 로 구분)\", line.Where({column}), text, " +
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
        CppGameDataCheckRefs(w, tables);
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

    private static void CppGameDataCheckRefs(Writer w, List<TableInfo> tables)
    {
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
    }
}
