namespace GameClient.Net;

// SkillShape·SkillEffect·SkillPhase(서버 Common::E*)와 MaxReach·MonsterAttackSkill 은 Shared/Schema/combat.yml 에서 생성된다(Gen/Combat.cs).

/// <summary>
/// 기술 한 줄(skills.csv). <c>GameData.Instance.Get&lt;SkillSpec&gt;(id)</c>. 수치는 <b>서버 판정과 같은 값</b>이다 -- 판정은 서버가
/// 하고, 클라이언트·봇은 사거리 밖·쿨다운 중처럼 보내 봐야 거절될 요청을 미리 거르고 모양을 그리는 데만 쓴다.
/// </summary>
/// <param name="OriginTarget">원의 중심이 조준한 대상인가(false = 시전자 둘레). 부채꼴·직선은 늘 시전자에서 대상 쪽.</param>
/// <param name="Cooldown">초.</param>
/// <param name="MaxTargets">범위 기술이 한 번에 맞히는 최대 수.</param>
/// <param name="Effect">자기 효과(Self 만). 다른 모양은 None.</param>
/// <param name="DurationMs">자기 효과가 켜져 있는 시간(Self 만). 다른 모양은 0.</param>
public readonly record struct SkillSpec(
    byte Id, string Key, string Name, SkillShape Shape, bool OriginTarget, float Range, float Size, float AngleDeg, float Width,
    int CastMs, double Cooldown, int Damage, float ProjectileSpeed, int MaxTargets,
    SkillEffect Effect = SkillEffect.None, int DurationMs = 0) : IDataRow
{
    // Key(문자열 열)와 이름이 겹쳐 표 찾기 열은 명시적으로 구현한다.
    uint IDataRow.Key => Id;

    public bool IsArea => Shape is not (SkillShape.Single or SkillShape.Self);

    /// <summary>자기에게 거는 효과(반사 처치 등). 대상도 바닥 모양도 없다.</summary>
    public bool IsSelf => Shape == SkillShape.Self;

    /// <summary>대상을 골라야 하나. 자기 둘레 원과 자기 효과는 대상이 없다.</summary>
    public bool NeedsTarget => !(Shape == SkillShape.Self || (Shape == SkillShape.Circle && !OriginTarget));

    public bool IsProjectile => ProjectileSpeed > 0f;

    /// <summary>시전자에서 닿는 가장 먼 곳(여유 전). 서버 <c>SkillSpec::Reach</c>. 직선은 끝 모서리(길이, 반폭)까지다.</summary>
    public float Reach => Shape switch
    {
        SkillShape.Single => Range,
        SkillShape.Self => 0f,
        SkillShape.Circle => OriginTarget ? Range + Size : Size,
        SkillShape.Fan => Size,
        _ => MathF.Sqrt((Size * Size) + (Width * 0.5f * Width * 0.5f)),
    };

    /// <summary>"베기(근접 5)"처럼 화면 문구용 한 줄.</summary>
    public string Describe()
    {
        if (IsSelf)
        {
            return $"{Name}({DurationMs / 1000.0:0.#}초 동안, {Cooldown:0.0#}초마다)";
        }

        var shape = Shape switch
        {
            SkillShape.Single => IsProjectile ? $"투사체 {Range:0.#}" : $"한 대상 {Range:0.#}",
            SkillShape.Circle => OriginTarget ? $"원 {Size:0.#}(사거리 {Range:0.#})" : $"둘레 원 {Size:0.#}",
            SkillShape.Fan => $"부채꼴 {AngleDeg:0}도 {Size:0.#}",
            _ => $"직선 {Size:0.#}x{Width:0.#}",
        };
        var cast = CastMs > 0 ? $", 시전 {CastMs / 1000.0:0.0#}초" : "";
        return $"{Name}({shape}{cast}, {Cooldown:0.0#}초마다 {Damage})";
    }
}

/// <summary>
/// 저장소 <c>Shared/Data/skills.csv</c>. <b>서버(ZoneServer <c>SkillTable</c>)와 같은 파일, 같은 검사</b>를 한다. 열 형식·범위·열거형·id 겹침은
/// <c>Shared/Schema/game-data.yml</c>에서 생성되고(Gen/GameData.cs, 행 <see cref="SkillRow"/>), 여기(OnLoaded)는 모양마다 맞는 열 조합과
/// 닿는 곳 상한(<see cref="MaxReach"/>)을 본 뒤 공개 타입 <see cref="SkillSpec"/>을 만든다. 다른 표를 보지 않으므로 PostLoad 가 없다
/// (직업 표가 이 표를 본다). Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed partial class SkillTable
{
    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < rows_.Count; index++)
        {
            var row = rows_[index];
            var spec = new SkillSpec(
                row.Id, row.Key, row.Name, row.Shape, row.Origin == SkillOrigin.Target, row.Range, row.Size, row.AngleDeg, row.Width,
                (int)row.CastMs, row.CooldownMs / 1000.0, row.Damage, row.ProjectileSpeed, row.MaxTargets, row.Effect, (int)row.DurationMs);
            if (Validate(spec) is { } reason)
            {
                // 이유의 첫 낱말이 열 이름이다("range ..."). 그 열 자리를 가리킨다.
                var column = reason[..reason.IndexOf(' ')];
                throw new InvalidDataException($"{Where(index, column)} {reason[(column.Length + 1)..]}");
            }

            AddSpec(spec);
        }
    }

    /// <summary>모양마다 맞는 열 조합인가. 틀리면 "열 이유", 맞으면 null. 서버 <c>ValidateSkill</c>(Data/SkillTable.h)과 같은 규칙.</summary>
    public static string? Validate(SkillSpec spec)
    {
        switch (spec.Shape)
        {
            case SkillShape.Self:
                // 자기에게 거는 효과. 대상·모양·피해·시전·투사체가 없고 효과와 지속 시간만 있다.
                if (spec.Effect == SkillEffect.None) return "effect self 는 효과가 있어야 한다(reflect_kill)";
                if (spec.DurationMs <= 0) return "duration_ms self 는 지속 시간이 있어야 한다";
                if (spec.OriginTarget) return "origin self 모양은 self 다";
                if (spec.Range != 0f || spec.Size != 0f || spec.AngleDeg != 0f || spec.Width != 0f) return "range self 는 range·size·angle·width 가 0 이다";
                if (spec.Damage != 0) return "damage self 는 피해가 없다(0)";
                if (spec.CastMs != 0) return "cast_ms self 는 시전이 없다(0)";
                if (spec.MaxTargets != 1) return "max_targets self 는 1 이다";
                break;
            case SkillShape.Single:
                if (!spec.OriginTarget) return "origin single 은 target 이다";
                if (spec.Range <= 0f) return "range single 은 사거리가 있어야 한다";
                if (spec.Size != 0f || spec.AngleDeg != 0f || spec.Width != 0f) return "size single 은 size·angle·width 가 0 이다";
                if (spec.MaxTargets != 1) return "max_targets single 은 1 이다";
                break;
            case SkillShape.Circle:
                if (spec.Size <= 0f) return "size circle 은 반지름이 있어야 한다";
                if (!spec.OriginTarget && spec.Range != 0f) return "range circle+self 는 대상이 없어 0 이다";
                if (spec.OriginTarget && spec.Range <= 0f) return "range circle+target 은 사거리가 있어야 한다";
                if (spec.AngleDeg != 0f || spec.Width != 0f) return "angle circle 은 angle·width 가 0 이다";
                break;
            default:
                if (spec.OriginTarget) return "origin fan·line 은 self 다(시전자에서 대상 쪽)";
                if (spec.Size <= 0f) return "size fan·line 은 크기가 있어야 한다";
                if (spec.Range <= 0f || spec.Range > spec.Size) return "range fan·line 의 사거리는 0 보다 크고 size 이하다";
                if (spec.Shape == SkillShape.Fan && (spec.AngleDeg <= 0f || spec.Width != 0f)) return "angle fan 은 0 보다 크고 360 이하, width 는 0 이다";
                if (spec.Shape == SkillShape.Line && (spec.Width <= 0f || spec.AngleDeg != 0f)) return "width line 은 폭이 있고 angle 은 0 이다";
                break;
        }

        if (spec.Shape != SkillShape.Self && (spec.Effect != SkillEffect.None || spec.DurationMs != 0)) return "effect 효과·duration_ms 는 self 모양만 쓴다(none·0)";
        if (spec.IsProjectile && spec.Shape != SkillShape.Single) return "projectile_speed 투사체는 single 만(대상을 따라간다)";
        if (spec.CastMs > 0 && spec.Shape == SkillShape.Single) return "cast_ms single 은 시전이 없다(0)";
        if (spec.Reach > MaxReach) return $"range 닿는 곳 {spec.Reach} 이 상한 {MaxReach} 을 넘는다(single = range, circle+target = range + size, fan = size, line = 끝 모서리 hypot(size, width / 2))";
        return null;
    }
}
