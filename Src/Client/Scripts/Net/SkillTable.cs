namespace GameClient.Net;

// 기술 enum 과 MaxReach·MonsterAttackSkill 은 Shared/Schema/combat.yml 에서 생성된다(Gen/Combat.cs).

/// <summary>
/// 판정은 서버가 한다. 클라이언트·봇은 사거리 밖·쿨다운 중처럼 보내 봐야 거절될 요청을 미리 거르고 모양을 그리는 데만 쓴다.
/// </summary>
/// <param name="IsOriginTarget">원의 중심이 조준한 대상인가(false = 시전자 둘레). 부채꼴·직선은 늘 시전자에서 대상 쪽.</param>
/// <param name="Cooldown">초.</param>
/// <param name="Effect">Self 만. 다른 모양은 None.</param>
/// <param name="DurationMs">Self 만. 다른 모양은 0.</param>
/// <param name="MpCost">쓸 때 깎이는 MP. 모자라면 서버가 NotEnoughMp 로 거절한다.</param>
/// <param name="Clip">쓸 때 트는 모델 동작("a|b" 면 모델에 있는 첫 것). 비면 기본 공격 동작.</param>
/// <param name="HitTimesMs">동작 시작(시전 끝)에서 타격마다 닿는 시각(ms, 커지는 순서). 서버가 이 시각마다 판정해 결과를 보낸다. 없으면 [0].</param>
/// <param name="Count">직선 투사체 한 타격의 개수 / 연쇄가 맞히는 대상 수.</param>
/// <param name="CasterMove">시전자 이동. 서버는 요청 순간 옮기고 Move 통지를 보낸다(본인은 그 자리를 되보낸다).</param>
/// <param name="Fx">연출 이름(클라이언트만, 서버는 읽지 않는다). 비면 동작·불꽃만.</param>
/// <param name="HitStopMs">내가 때리거나 맞은 타격의 히트스톱(실제 시간 ms).</param>
/// <param name="Shake">내가 때린 타격의 화면 흔들림 폭(m).</param>
/// <param name="Tint">연출 색 #rrggbb(비면 기본색). Godot 을 모르는 코드라 글자 그대로 둔다.</param>
public readonly record struct SkillSpec(
    Byte Id, string Key, string Name, SkillShape Shape, bool IsOriginTarget, float Range, float Size, float AngleDeg,
    float Width,
    Int32 CastMs, double Cooldown, Int32 Damage, float ProjectileSpeed, Int32 MaxTargets,
    SkillEffect Effect = SkillEffect.None, Int32 DurationMs = 0, Int32 MpCost = 0,
    string Clip = "", IReadOnlyList<Int32>? HitTimesMs = null, Byte Count = 1, float SpreadDeg = 0f,
    float ChainRange = 0f, SkillMove CasterMove = SkillMove.None, float MoveDistance = 0f, Int32 MoveFromMs = 0,
    Int32 MoveToMs = 0, string Fx = "", Int32 HitStopMs = SkillSpec.DefaultHitStopMs,
    float Shake = SkillSpec.DefaultShake, string Tint = "") : IDataRow
{
    // Key(문자열 열)와 이름이 겹쳐 표 찾기 열은 명시적으로 구현한다.
    UInt32 IDataRow.Key => Id;

    public const double MsPerSecond = 1000.0;
    // game-data.yml hit_stop_ms·shake 기본값과 같다
    public const Int32 DefaultHitStopMs = 50;
    public const float DefaultShake = 0.06f;

    // 직선은 폭의 반만큼 양옆으로
    private const float LineHalfWidthRatio = 0.5f;

    public bool IsArea => Shape is not (SkillShape.Single or SkillShape.Self);

    /// <summary>대상도 바닥 모양도 없다(반사 처치 등).</summary>
    public bool IsSelf => Shape == SkillShape.Self;

    public bool NeedsTarget => !(Shape == SkillShape.Self || (Shape == SkillShape.Circle && !IsOriginTarget));

    public bool IsProjectile => ProjectileSpeed > 0f;

    /// <summary>쏘는 순간 직선 위 대상을 정하고 거리/속도 뒤에 맞는다(대상이 없어도 보는 방향으로).</summary>
    public bool IsStraightProjectile => Shape == SkillShape.Line && IsProjectile;

    public bool IsLunge => CasterMove is SkillMove.Lunge or SkillMove.Charge;

    /// <summary>동작을 시작하고 첫 타격이 닿기까지(ms). 0 이면 동작은 클립 길이로 어림한다.</summary>
    public Int32 FirstHitMs => HitTimesMs is { Count: > 0 } times ? times[0] : 0;

    /// <summary>마지막 타격까지(ms). 범위 기술은 서버가 이때까지 시전 중으로 보고 다른 기술을 거절한다.</summary>
    public Int32 LastHitMs => HitTimesMs is { Count: > 0 } times ? times[^1] : 0;

    /// <summary>여유를 더하기 전 값. 서버 <c>SkillSpec::Reach</c>와 같아야 한다.</summary>
    public float Reach => Shape switch
    {
        SkillShape.Single => Range,
        SkillShape.Self => 0f,
        SkillShape.Circle => IsOriginTarget ? Range + Size : Size,
        SkillShape.Fan => Size,
        SkillShape.Chain => Range,
        _ => MathF.Sqrt((Size * Size) + (Width * LineHalfWidthRatio * Width * LineHalfWidthRatio)),
    };

    /// <summary>
    /// 대상 0 + 그 대상 쪽 방향으로 보낼 때 distance 거리의 대상에 닿는가.
    /// 원+target 은 서버가 원 중심을 그 방향 range 앞에 두므로 Reach 안이어도 가까우면 빗나간다.
    /// </summary>
    public bool CanReachAimedAt(float distance, float slack) =>
        Shape == SkillShape.Circle && IsOriginTarget
            ? MathF.Abs(distance - Range) <= Size + slack
            : distance <= Reach + slack;

    public string Describe()
    {
        if (CasterMove == SkillMove.Blink)
        {
            return $"{Name}(앞으로 {MoveDistance:0.#} 순간 이동, {Cooldown:0.0#}초마다)";
        }

        if (IsSelf)
        {
            return $"{Name}({DurationMs / MsPerSecond:0.#}초 동안, {Cooldown:0.0#}초마다)";
        }

        var shape = Shape switch
        {
            SkillShape.Single => IsProjectile ? $"투사체 {Range:0.#}" : $"한 대상 {Range:0.#}",
            SkillShape.Circle => IsOriginTarget ? $"원 {Size:0.#}(사거리 {Range:0.#})" : $"둘레 원 {Size:0.#}",
            SkillShape.Fan => $"부채꼴 {AngleDeg:0}도 {Size:0.#}",
            SkillShape.Chain => $"연쇄 {Count}명 {Range:0.#}",
            _ => IsStraightProjectile
                ? $"투사체 {Size:0.#}" + (Count > 1 ? $" x{Count}" : "")
                : $"직선 {Size:0.#}x{Width:0.#}",
        };
        var cast = CastMs > 0 ? $", 시전 {CastMs / MsPerSecond:0.0#}초" : "";
        var lunge = IsLunge ? $", 돌진 {MoveDistance:0.#}" : "";
        return $"{Name}({shape}{cast}{lunge}, {Cooldown:0.0#}초마다 {Damage})";
    }
}

/// <summary>
/// 서버(ZoneServer <c>SkillTable</c>)와 같은 파일·같은 검사다. 열 읽기는 game-data.yml 에서 생성되고(행 <see cref="SkillRow"/>),
/// 여기는 열 조합 검사 뒤 공개 타입 <see cref="SkillSpec"/>을 만든다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed partial class SkillTable
{
    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var row = _rows[index];
            var spec = new SkillSpec(
                row.Id, row.Key, row.Name, row.Shape, row.Origin == SkillOrigin.Target, row.Range, row.Size,
                row.AngleDeg, row.Width,
                (Int32)row.CastMs, row.CooldownMs / SkillSpec.MsPerSecond, row.Damage, row.ProjectileSpeed,
                row.MaxTargets, row.Effect,
                (Int32)row.DurationMs, row.MpCost, row.Clip, row.HitTimesMs, row.Count, row.SpreadDeg, row.ChainRange,
                row.CasterMove, row.MoveDistance, row.MoveFromMs, row.MoveToMs, row.Fx, row.HitStopMs, row.Shake,
                row.Tint);
            if (Validate(spec) is { } reason)
            {
                // 이유의 첫 낱말이 열 이름이다("range ..."). 그 열 자리를 가리킨다.
                var column = reason[..reason.IndexOf(' ')];
                throw new InvalidDataException($"{Where(index, column)} {reason[(column.Length + 1)..]}");
            }

            AddSpec(spec);
        }
    }

    /// <summary>틀리면 "열 이유", 맞으면 null. 서버 <c>ValidateSkill</c>(Data/SkillTable.h)과 같은 규칙.</summary>
    public static string? Validate(SkillSpec spec)
    {
        switch (spec.Shape)
        {
            case SkillShape.Self:
                if (spec.CasterMove == SkillMove.Blink)
                {
                    if (spec.Effect != SkillEffect.None
                        || spec.DurationMs != 0) return "effect 점멸(self + blink)은 효과·지속 시간이 없다(none·0)";
                }
                else if (spec.Effect == SkillEffect.None) return "effect self 는 효과가 있어야 한다(reflect_kill)";
                else if (spec.DurationMs <= 0) return "duration_ms self 는 지속 시간이 있어야 한다";
                if (spec.IsOriginTarget) return "origin self 모양은 self 다";
                if (spec.Range != 0f || spec.Size != 0f || spec.AngleDeg != 0f
                    || spec.Width != 0f) return "range self 는 range·size·angle·width 가 0 이다";
                if (spec.Damage != 0) return "damage self 는 피해가 없다(0)";
                if (spec.CastMs != 0) return "cast_ms self 는 시전이 없다(0)";
                if (spec.MaxTargets != 1) return "max_targets self 는 1 이다";
                break;
            case SkillShape.Single:
                if (!spec.IsOriginTarget) return "origin single 은 target 이다";
                if (spec.Range <= 0f) return "range single 은 사거리가 있어야 한다";
                if (spec.Size != 0f || spec.AngleDeg != 0f
                    || spec.Width != 0f) return "size single 은 size·angle·width 가 0 이다";
                if (spec.MaxTargets != 1) return "max_targets single 은 1 이다";
                break;
            case SkillShape.Circle:
                if (spec.Size <= 0f) return "size circle 은 반지름이 있어야 한다";
                if (!spec.IsOriginTarget && spec.Range != 0f) return "range circle+self 는 대상이 없어 0 이다";
                if (spec.IsOriginTarget && spec.Range <= 0f) return "range circle+target 은 사거리가 있어야 한다";
                if (spec.AngleDeg != 0f || spec.Width != 0f) return "angle circle 은 angle·width 가 0 이다";
                break;
            case SkillShape.Chain:
                if (spec.IsOriginTarget) return "origin chain 은 self 다(시전자에서 보는 쪽)";
                if (spec.Range <= 0f) return "range chain 은 사거리가 있어야 한다";
                if (spec.Size != 0f || spec.Width != 0f) return "size chain 은 size·width 가 0 이다";
                if (spec.AngleDeg <= 0f || spec.AngleDeg > MaxFanAngleDeg) return "angle chain 은 0 보다 크고 360 이하다";
                if (spec.MaxTargets != spec.Count) return "max_targets chain 은 count 와 같다";
                break;
            default:
                if (spec.IsOriginTarget) return "origin fan·line 은 self 다(시전자에서 대상 쪽)";
                if (spec.Size <= 0f) return "size fan·line 은 크기가 있어야 한다";
                if (spec.Range <= 0f || spec.Range > spec.Size) return "range fan·line 의 사거리는 0 보다 크고 size 이하다";
                if (spec.Shape == SkillShape.Fan
                    && (spec.AngleDeg <= 0f || spec.AngleDeg > MaxFanAngleDeg
                        || spec.Width != 0f)) return "angle fan 은 0 보다 크고 360 이하, width 는 0 이다";
                if (spec.Shape == SkillShape.Line
                    && (spec.Width <= 0f || spec.AngleDeg != 0f)) return "width line 은 폭이 있고 angle 은 0 이다";
                break;
        }

        if (spec.Shape != SkillShape.Self
            && (spec.Effect != SkillEffect.None || spec.DurationMs != 0)) return "effect 효과·duration_ms 는 self 모양만 " +
            "쓴다(none·0)";
        if (spec.IsProjectile
            && spec.Shape is not (SkillShape.Single or SkillShape.Line)) return "projectile_speed 투사체는 " +
            "single(대상을 따라간다)·line(직선)만";
        if (spec.IsStraightProjectile && spec.CastMs > 0) return "cast_ms 직선 투사체는 시전이 없다(0)";
        if (spec.CastMs > 0 && spec.Shape == SkillShape.Single) return "cast_ms single 은 시전이 없다(0)";
        var hitTimes = spec.HitTimesMs ?? [0];
        for (var index = 1; index < hitTimes.Count; index++)
        {
            if (hitTimes[index] <= hitTimes[index - 1]) return "hit_times_ms 타격 시각은 커지는 순서다";
        }

        if (spec.IsSelf && hitTimes.Count != 1) return "hit_times_ms self 는 타격이 없어 하나다(효과는 0, 점멸은 사라지는 때)";
        if (spec.IsSelf && spec.CasterMove != SkillMove.Blink && hitTimes[0] != 0) return "hit_times_ms self 효과는 0 하나다";
        if (ValidateExtras(spec) is { } extra) return extra;
        if (spec.Reach > MaxReach) return $"range 닿는 곳 {spec.Reach} 이 상한 {MaxReach} 을 넘는다(single = range, " +
            $"circle+target = range + size, fan = size, line = 끝 모서리 hypot(size, width / 2), chain = range)";
        return null;
    }

    // 부채꼴 전체 각의 상한(한 바퀴)
    private const float MaxFanAngleDeg = 360f;

    // 시전자 이동·여러 개 열. 서버 ValidateExtras 와 같은 순서·문구.
    private static string? ValidateExtras(SkillSpec spec)
    {
        var isChain = spec.Shape == SkillShape.Chain;
        if (spec.Count > 1 && !spec.IsStraightProjectile && !isChain) return "count 여러 개는 직선 투사체" +
            "(line + projectile_speed)와 chain 만";
        if (spec.SpreadDeg != 0f
            && (spec.Count <= 1 || !spec.IsStraightProjectile)) return "spread_deg 퍼짐은 직선 투사체 여러 개(count > 1)만";
        if (spec.ChainRange > 0f != isChain) return "chain_range chain 만 튀는 거리가 있다(0 보다 크다)";
        if (spec.CasterMove == SkillMove.None)
        {
            return spec.MoveDistance != 0f || spec.MoveFromMs != 0 || spec.MoveToMs != 0
                ? "move_distance 시전자 이동이 없으면 move_distance·move_from_ms·move_to_ms 는 0 이다"
                : null;
        }

        if (spec.MoveDistance <= 0f) return "move_distance 시전자 이동은 거리가 있어야 한다";
        if (spec.MoveToMs < spec.MoveFromMs) return "move_to_ms 이동 끝은 시작(move_from_ms) 이상이다";
        if (spec.CastMs != 0) return "cast_ms 시전자 이동 기술은 시전이 없다(0)";
        var isBlink = spec.CasterMove == SkillMove.Blink;
        if (isBlink != spec.IsSelf) return "caster_move blink 는 self 모양만, lunge·charge 는 범위 모양만";
        if (!isBlink && !spec.IsArea) return "caster_move lunge·charge 는 범위 모양(circle·fan·line·chain)만";
        return null;
    }
}
