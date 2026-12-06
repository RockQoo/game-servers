namespace GameClient.Net;

// 행 LevelSpec(level·exp_to_next·hp_pct·attack_pct)과 LevelTable 읽기(형식·범위·레벨 겹침)는 Shared/Schema/game-data.yml 에서 생성된다(Gen/GameData.cs).

/// <summary>
/// 레벨 한 줄(levels.csv). <c>GameData.Instance.Get&lt;LevelSpec&gt;(level)</c>. 서버 <c>LevelSpec</c>과 같은 값이다.
/// ExpToNext = 다음 레벨까지 모아야 하는 경험치(0 = 최대 레벨, 마지막 줄만), HpPct·AttackPct = 직업 최대 HP·기술 피해에 곱하는 백분율(레벨 1 은 100).
/// 화면의 최대 HP 는 서버가 보낸 값을 쓴다.
/// </summary>
public readonly partial record struct LevelSpec
{
    public bool IsMax => ExpToNext == 0;
}

/// <summary>
/// 저장소 <c>Shared/Data/levels.csv</c>. <b>서버(ZoneServer <c>LevelTable</c>)와 같은 파일, 같은 검사</b>를 한다 -- 1 부터 빈 칸 없이, 레벨 1 은
/// hp_pct·attack_pct 100, exp_to_next 는 마지막 줄만 0(최대 레벨)(OnLoaded). 틀리면 "파일:줄 열" 과 함께 <see cref="InvalidDataException"/>.
/// 다른 표를 보지 않으므로 PostLoad 는 없다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed partial class LevelTable
{
    /// <summary>최대 레벨(마지막 줄).</summary>
    public byte MaxLevel => rows_[^1].Level;

    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var spec = rows_[index];
            if (spec.Level != index + 1)
            {
                throw new InvalidDataException($"{Where(index, "level")} 레벨은 1 부터 빈 칸 없이 하나씩이다: {index + 1} 자리에 {spec.Level}");
            }

            if (spec.Level == 1 && (spec.HpPct != 100 || spec.AttackPct != 100))
            {
                throw new InvalidDataException($"{Where(index, "hp_pct")} 레벨 1 의 hp_pct·attack_pct 는 100 이어야 한다(직업 수치 그대로 시작): {spec.HpPct}·{spec.AttackPct}");
            }

            if (index > 0 && rows_[index - 1].IsMax)
            {
                throw new InvalidDataException($"{Where(index, "level")} 레벨 {rows_[index - 1].Level} 의 exp_to_next 가 0(최대 레벨)인데 뒤에 줄이 더 있다");
            }
        }

        if (rows_.Count == 0)
        {
            throw new InvalidDataException($"{table.Name} 에 레벨이 하나도 없다");
        }

        if (!rows_[^1].IsMax)
        {
            throw new InvalidDataException($"{table.Name} 마지막 줄(레벨 {rows_[^1].Level})의 exp_to_next 는 0(최대 레벨)이어야 한다: {rows_[^1].ExpToNext}");
        }
    }

    /// <summary>
    /// 그 레벨에서 다음 레벨까지 필요한 양. 최대 레벨이거나 표보다 높은 레벨(표를 줄였다)이면 0 -- 서버도 그 레벨에선 더 모으지 않는다.
    /// </summary>
    public int ExpToNext(byte level) => byKey_.TryGetValue(level, out var spec) ? spec.ExpToNext : 0;

    /// <summary>레벨 1·경험치 0 부터 모은 전체 양(아래 레벨들의 exp_to_next 합 + 지금 경험치). 두 값의 차가 이번에 받은 경험치다.</summary>
    public long TotalExp(Packets.LevelInfo level)
    {
        long total = level.Exp;
        foreach (var spec in rows_.Where(spec => spec.Level < level.Level))
        {
            total += spec.ExpToNext;
        }

        return total;
    }

    /// <summary>경험치 막대 비율(0~1). 최대 레벨이면 1.</summary>
    public float ExpRatio(Packets.LevelInfo level)
    {
        var need = ExpToNext(level.Level);
        return need <= 0 ? 1f : Math.Clamp((float)level.Exp / need, 0f, 1f);
    }

    /// <summary>화면 한 줄: "Lv 3  50 / 350" 또는 최대면 "Lv 10 (최대)".</summary>
    public string Describe(Packets.LevelInfo level)
    {
        var need = ExpToNext(level.Level);
        return need <= 0 ? $"Lv {level.Level} (최대)" : $"Lv {level.Level}  {level.Exp} / {need}";
    }
}
