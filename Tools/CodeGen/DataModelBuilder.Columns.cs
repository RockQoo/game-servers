using System.Globalization;

namespace CodeGen;

// 열 하나: 타입(정수·float·string·id·열거형·목록) → 범위(min·max, 목록 개수) → default·empty 값 → C++ include.
internal sealed partial class DataModelBuilder
{
    private ColumnInfo ResolveColumn(TableDef table, ColumnDef col)
    {
        var info = new ColumnInfo(col)
        {
            IsInCpp = table.Cpp is not null && col.IsInCpp,
            IsInCs = table.Cs is not null && col.IsInCs,
        };
        info.CppField = col.Cpp ?? DataModel.Camel(col.Name);
        info.CsField = col.Cs ?? DataModel.Pascal(col.Name);
        var label = $"{table.Name}.{col.Name}";
        checkIdent(col.Name, col.Where, "열 이름", false, false);
        checkDoc(col.Doc, col.Where, label);
        if (info.IsInCpp)
        {
            checkIdent(info.CppField, col.Where, "C++ 필드", true, false);
        }

        if (info.IsInCs)
        {
            checkIdent(info.CsField, col.Where, "C# 필드", false, true);
        }

        if (!col.IsInCpp && !col.IsInCs && (col.Ref is not null || table.Key == col.Name))
        {
            fail(col.Where, $"{label}: 어느 쪽도 읽지 않는 열에 key·ref 를 걸었다");
        }

        ResolveType(info, col.TypeText, col.TypeWhere, label, isListAllowed: true);
        if (info.Kind == ColumnKind.List)
        {
            ResolveListBounds(info, col, label);
        }
        else
        {
            ResolveScalarBounds(info, col, label);
        }

        if (col.Names is not null && info.Kind != ColumnKind.Enum)
        {
            fail(col.Where, $"{label}: names 는 열거형 열만 쓴다");
        }

        if (col.IsOptional && (col.Default is not null || col.Empty is not null))
        {
            fail(col.Where, $"{label}: optional 이면 default·empty 를 같이 쓰지 않는다(없으면 값 없음)");
        }

        if (col.With is not null && !col.IsOptional)
        {
            fail(col.Where, $"{label}: with 는 optional 열끼리 쓴다");
        }

        info.Default = col.Default is { } d ? ResolveValue(info, d, col.Where, label, "default") : null;
        info.Empty = col.Empty is { } e ? ResolveValue(info, e, col.Where, label, "empty") : null;
        if (info.IsInCpp)
        {
            AddOutputs(info);
        }

        return info;
    }

    private void ResolveListBounds(ColumnInfo info, ColumnDef col, string label)
    {
        if (info.Item is { } item)
        {
            item.Min = ResolveBound(col.Min, item, label, "min", isRequired: true);
            item.Max = ResolveBound(col.Max, item, label, "max", isRequired: true);
            CheckOrder(item.Min, item.Max, col.Where, label);
        }

        var count = new ColumnInfo(col)
        {
            Kind = ColumnKind.Int,
            Prim = TypeInfo.AllTypes["int32"],
            IsInCpp = info.IsInCpp,
            IsInCs = info.IsInCs
        };
        info.MinCount = ResolveBound(col.MinCount, count, label, "minCount", isRequired: true);
        info.MaxCount = ResolveBound(col.MaxCount, count, label, "maxCount", isRequired: true);
        CheckOrder(info.MinCount, info.MaxCount, col.Where, label);
        if (info.MinCount is { Value: < 0 })
        {
            fail(col.Where, $"{label}: minCount 는 0 이상이다");
        }

        if (col.Default is not null || col.Empty is not null || col.IsOptional)
        {
            fail(col.Where, $"{label}: list 는 default·empty·optional 을 쓰지 않는다(빈 칸 = 개수 0 → minCount 로 막는다)");
        }
    }

    private void ResolveScalarBounds(ColumnInfo info, ColumnDef col, string label)
    {
        if (col.MinCount is not null || col.MaxCount is not null || col.IsUnique)
        {
            fail(col.Where, $"{label}: minCount·maxCount·unique 는 list 열만 쓴다");
        }

        var isRanged = info.Kind is ColumnKind.Int or ColumnKind.Float or ColumnKind.Id
                     || info.Kind == ColumnKind.Enum && info.Names == EnumNames.Number;
        if (isRanged)
        {
            info.Min = ResolveBound(col.Min, info, label, "min", isRequired: true);
            info.Max = ResolveBound(col.Max, info, label, "max", isRequired: true);
            CheckOrder(info.Min, info.Max, col.Where, label);
        }
        else if (col.Min is not null || col.Max is not null)
        {
            fail(col.Where, $"{label}: min·max 는 정수·float·id·숫자 열거형 열만 쓴다");
        }
    }

    private void ResolveType(ColumnInfo info, string typeText, string where, string label, bool isListAllowed)
    {
        if (isListAllowed && typeText.StartsWith(ListPrefix, StringComparison.Ordinal) && typeText.EndsWith('>'))
        {
            info.Kind = ColumnKind.List;
            var item = new ColumnInfo(info.Def) { IsInCpp = info.IsInCpp, IsInCs = info.IsInCs };
            ResolveType(item, typeText[ListPrefix.Length..^1], where, label, isListAllowed: false);
            if (item.Kind is not (ColumnKind.Int or ColumnKind.Id))
            {
                fail(where, $"{label}: list 항목은 정수 또는 id 다({typeText})");
            }

            info.Item = item;
            return;
        }

        switch (typeText)
        {
            case "float":
                info.Kind = ColumnKind.Float;
                return;
            case "string":
                info.Kind = ColumnKind.String;
                return;
        }

        if (TypeInfo.AllTypes.TryGetValue(typeText, out var prim) && prim.IsInteger && !prim.IsSize)
        {
            info.Kind = ColumnKind.Int;
            info.Prim = prim;
            return;
        }

        if (wire.Ids.TryGetValue(typeText, out var id))
        {
            info.Kind = ColumnKind.Id;
            info.Id = id.Def;
            info.Prim = id.Def.Type;
            return;
        }

        if (wire.Enums.TryGetValue(typeText, out var e))
        {
            info.Kind = ColumnKind.Enum;
            info.Enum = e.Def;
            info.Prim = e.Def.Type;
            info.Names = info.Def.Names switch
            {
                null or "snake" => EnumNames.Snake,
                "exact" => EnumNames.Exact,
                "number" => EnumNames.Number,
                var other => Bad(EnumNames.Snake, $"names 는 snake·exact·number 다({other})"),
            };
            if (info.IsInCs && e.Def.CsName is null)
            {
                fail(where, $"{label}: 열거형 {typeText} 는 C# 에 없다(cs: false) -- 이 열을 C# 이 읽으면 열거형에 cs 이름을 준다");
            }

            if (e.Def.HasCsConsts && info.IsInCs)
            {
                fail(where, $"{label}: 열거형 {typeText} 는 C# 에서 상수 클래스(csConsts)라 열 타입으로 못 쓴다");
            }

            return;
        }

        fail(where,
            $"{label}: 모르는 타입 '{typeText}'(int8~int64·uint8~uint32·float·string·ids.yml 의 id·열거형·list<정수|id>)");
        info.Kind = ColumnKind.String;

        T Bad<T>(T fallback, string message)
        {
            fail(where, $"{label}: {message}");
            return fallback;
        }
    }

    private Bound? ResolveBound((string Text, string Where)? located, ColumnInfo info, string label, string what,
        bool isRequired)
    {
        if (located is not { } loc)
        {
            if (isRequired)
            {
                fail(info.Def.Where, $"{label}: {what} 가 없다(범위는 늘 적는다)");
            }

            return null;
        }

        var isFloat = info.Kind == ColumnKind.Float;
        if (double.TryParse(loc.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out var number))
        {
            if (!isFloat
                && (number != Math.Floor(number) || loc.Text.Contains('.') || loc.Text.Contains('e')
                    || loc.Text.Contains('E')))
            {
                fail(loc.Where, $"{label}: {what} {loc.Text} 이 정수가 아니다");
                return null;
            }

            return CheckFits(new Bound(number, loc.Text, null), info, label, what, loc.Where);
        }

        if (!consts.TryGetValue(loc.Text, out var def))
        {
            fail(loc.Where, $"{label}: {what} '{loc.Text}' 은 숫자도 Schema 상수도 아니다");
            return null;
        }

        if (info.IsInCpp && !def.IsInCpp || info.IsInCs && !def.IsInCs)
        {
            fail(loc.Where, $"{label}: {what} 상수 {loc.Text} 가 이 열을 읽는 언어에 없다");
            return null;
        }

        if (def.Type.IsInteger)
        {
            if (isFloat)
            {
                fail(loc.Where, $"{label}: float 열의 {what} 에 정수 상수 {loc.Text} 를 썼다(float 상수를 쓴다)");
                return null;
            }

            return intValues.TryGetValue(def.Name, out var value)
                ? CheckFits(new Bound(value, loc.Text, def), info, label, what, loc.Where) : null;
        }

        if (!isFloat)
        {
            fail(loc.Where, $"{label}: 정수 열의 {what} 에 float 상수 {loc.Text} 를 썼다");
            return null;
        }

        if (def.Literal is null)
        {
            fail(loc.Where, $"{label}: {what} 상수 {loc.Text} 는 식(expr)이라 범위에 못 쓴다(값을 적은 상수만)");
            return null;
        }

        var floatValue = double.Parse(def.Literal, NumberStyles.Float, CultureInfo.InvariantCulture);
        return new Bound(floatValue, loc.Text, def);
    }

    private Bound? CheckFits(Bound bound, ColumnInfo info, string label, string what, string where)
    {
        if (info.Kind == ColumnKind.Float)
        {
            return bound;
        }

        var prim = info.Prim ?? TypeInfo.AllTypes["int64"];
        if (bound.Value < prim.Min || bound.Value > prim.Max)
        {
            fail(where, $"{label}: {what} {bound.Text} 이 {prim.Name} 범위({prim.Min} ~ {prim.Max}) 밖이다");
            return null;
        }

        // 읽는 함수(C++ CsvFile::Row::Int 는 int64, C# CsvTable.Row.Int 는 int)가 받는 범위.
        if (info.IsInCs && (bound.Value < Int32.MinValue || bound.Value > Int32.MaxValue))
        {
            fail(where, $"{label}: {what} {bound.Text} 이 C# 읽기(int) 범위 밖이다");
            return null;
        }

        return bound;
    }

    private void CheckOrder(Bound? min, Bound? max, string where, string label)
    {
        if (min is not null && max is not null && min.Value > max.Value)
        {
            fail(where, $"{label}: min({min.Text}) 이 max({max.Text}) 보다 크다");
        }
    }

    private string? ResolveValue(ColumnInfo info, string text, string where, string label, string what)
    {
        switch (info.Kind)
        {
            case ColumnKind.String:
                if (text.Contains('"') || text.Contains('\\'))
                {
                    fail(where, $"{label}: {what} 문자열에 \" 나 \\ 를 쓰지 않는다");
                }

                return text;
            case ColumnKind.Float:
                if (!double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var f))
                {
                    fail(where, $"{label}: {what} '{text}' 이 숫자가 아니다");
                    return null;
                }

                if (info.Min is { } fmin && f < fmin.Value || info.Max is { } fmax && f > fmax.Value)
                {
                    fail(where, $"{label}: {what} {text} 이 범위 밖이다");
                }

                return text;
            case ColumnKind.Int or ColumnKind.Id:
                if (!Int64.TryParse(text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var n))
                {
                    fail(where, $"{label}: {what} '{text}' 이 정수가 아니다");
                    return null;
                }

                if (info.Min is { } min && n < min.Value || info.Max is { } max && n > max.Value)
                {
                    fail(where, $"{label}: {what} {text} 이 범위 밖이다");
                }

                return text;
            case ColumnKind.Enum:
                if (info.Enum!.Values.FirstOrDefault(v => v.Name == text) is not { } value)
                {
                    fail(where, $"{label}: {what} '{text}' 은 {info.Enum.Name} 의 열거자가 아니다");
                    return null;
                }

                if (info.IsInCs && !value.IsInCs)
                {
                    fail(where, $"{label}: {what} {text} 가 C# 열거형에 없다");
                }

                return text;
            default:
                return null;
        }
    }

    private void AddOutputs(ColumnInfo info)
    {
        if (info.Item is { } item)
        {
            AddOutputs(item);
        }

        if (info.Id is { } id)
        {
            _model.CppOutputs.Add(wire.Ids[id.Name].Output);
        }

        if (info.Enum is { } e)
        {
            _model.CppOutputs.Add(wire.Enums[e.Name].Output);
        }

        foreach (var bound in new[] { info.Min, info.Max, info.MinCount, info.MaxCount, info.Item?.Min,
            info.Item?.Max })
        {
            if (bound?.Const is { } c && constFiles.TryGetValue(c.Name, out var output))
            {
                _model.CppOutputs.Add(output);
            }
        }
    }
}
