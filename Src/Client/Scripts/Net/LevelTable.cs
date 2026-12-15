namespace GameClient.Net;

// 행 LevelSpec 과 LevelTable 읽기는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs). 여기는 훅만.

/// <summary>
/// HpPct·AttackPct 는 직업 최대 HP·기술 피해에 곱하는 백분율이다. 화면의 최대 HP 는 이것으로 셈하지 않고 서버가 보낸 값을 쓴다.
/// </summary>
public readonly partial record struct LevelSpec
{
    public bool IsMax => ExpToNext == 0;
}

/// <summary>
/// 서버(ZoneServer <c>LevelTable</c>)와 같은 파일·같은 검사다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed partial class LevelTable
{
    // 레벨 1 은 직업 수치 그대로(백분율 100)
    private const Int32 HundredPercent = 100;

    public Byte MaxLevel => _rows[^1].Level;

    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var spec = _rows[index];
            if (spec.Level != index + 1)
            {
                throw new InvalidDataException(
                    $"{Where(index, "level")} 레벨은 1 부터 빈 칸 없이 하나씩이다: {index + 1} 자리에 {spec.Level}");
            }

            if (spec.Level == 1 && (spec.HpPct != HundredPercent || spec.AttackPct != HundredPercent))
            {
                throw new InvalidDataException(
                    $"{Where(index, "hp_pct")} 레벨 1 의 hp_pct·attack_pct 는 100 이어야 한다(직업 수치 그대로 시작): " +
                    $"{spec.HpPct}·{spec.AttackPct}");
            }

            if (index > 0 && _rows[index - 1].IsMax)
            {
                throw new InvalidDataException(
                    $"{Where(index, "level")} 레벨 {_rows[index - 1].Level} 의 exp_to_next 가 0(최대 레벨)인데 뒤에 줄이 더 있다");
            }
        }

        if (_rows.Count == 0)
        {
            throw new InvalidDataException($"{table.Name} 에 레벨이 하나도 없다");
        }

        if (!_rows[^1].IsMax)
        {
            throw new InvalidDataException(
                $"{table.Name} 마지막 줄(레벨 {_rows[^1].Level})의 exp_to_next 는 0(최대 레벨)이어야 한다: {_rows[^1].ExpToNext}");
        }
    }

    /// <summary>최대 레벨이거나 표보다 높은 레벨(표를 줄였다)이면 0: 서버도 그 레벨에선 더 모으지 않는다.</summary>
    public Int32 ExpToNext(Byte level) => _byKey.TryGetValue(level, out var spec) ? spec.ExpToNext : 0;

    /// <summary>레벨 1·경험치 0 부터 모은 전체 양. 두 값의 차가 이번에 받은 경험치다.</summary>
    public Int64 TotalExp(Packets.LevelInfo level)
    {
        Int64 total = level.Exp;
        foreach (var spec in _rows.Where(spec => spec.Level < level.Level))
        {
            total += spec.ExpToNext;
        }

        return total;
    }

    /// <summary>최대 레벨이면 1.</summary>
    public float ExpRatio(Packets.LevelInfo level)
    {
        var need = ExpToNext(level.Level);
        return need <= 0 ? 1f : Math.Clamp((float)level.Exp / need, 0f, 1f);
    }

    public string Describe(Packets.LevelInfo level)
    {
        var need = ExpToNext(level.Level);
        return need <= 0 ? $"Lv {level.Level} (최대)" : $"Lv {level.Level}  {level.Exp} / {need}";
    }
}
