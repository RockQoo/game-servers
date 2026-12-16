namespace GameClient.Net;

/// <summary>
/// 시전 기술을 보내는 순간 미리 막고(서버 시전 통지가 오기 전에 다른 기술을 보내지 않게) 서버 통지(CastStart·CastCancel)로 맞춘다.
/// 막는 시간은 시전 + 마지막 타격까지다: 서버는 범위 기술의 남은 타격이 끝날 때까지 다른 기술을 Casting 으로 거절한다.
/// 서버가 거절하면 CastStart 가 오지 않으므로 미리 막은 것을 푼다. 클라이언트·봇 공용.
/// <paramref name="marginSeconds"/> = 막는 시간 뒤에 더하는 여유(초). 서버 타격·시전 끝은 존 틱(50ms) 단위라 봇은 여유를 둔다(BotServer 와 같은 0.1초).
/// 클라이언트는 0: 사람 입력은 그만큼 기다리게 하지 않는다.
/// </summary>
public sealed class CastLock(double marginSeconds = 0)
{
    // 보냈지만 아직 CastStart 를 못 받은 시전 기술(0 = 없음)
    private Byte _awaitingSkill;

    /// <summary>초. 이 전엔 기술을 보내지 않는다.</summary>
    public double Until { get; private set; }

    public bool IsCasting(double now) => now < Until;

    public void OnSent(SkillSpec skill, double now)
    {
        // 시전 없는 범위 기술도 타격이 늦으면 서버가 마지막 타격까지 막는다(연타·돌진 등).
        if (skill.CastMs <= 0 && !(skill.IsArea && skill.LastHitMs > 0))
        {
            return;
        }

        _awaitingSkill = skill.Id;
        Until = now + ((skill.CastMs + skill.LastHitMs) / SkillSpec.MsPerSecond) + marginSeconds;
    }

    /// <summary>내 Swing(동작 시작) 통지. 서버는 이때부터 마지막 타격까지 막으므로 받은 시각에서 다시 잰다(늦게 받은 만큼 넉넉하다).</summary>
    public void OnSwing(SkillSpec skill, double now)
    {
        if (!skill.IsArea)
        {
            return;
        }

        _awaitingSkill = 0;
        Until = Math.Max(Until, now + (skill.LastHitMs / SkillSpec.MsPerSecond) + marginSeconds);
    }

    /// <summary><paramref name="durationMs"/> = 통지의 시전 시간, <paramref name="lastHitMs"/> = 그 기술의 마지막 타격 시각.</summary>
    public void OnCastStart(Int32 durationMs, Int32 lastHitMs, double now)
    {
        _awaitingSkill = 0;
        Until = now + ((durationMs + lastHitMs) / SkillSpec.MsPerSecond) + marginSeconds;
    }

    public void OnCastCancel()
    {
        _awaitingSkill = 0;
        Until = 0;
    }

    public void OnRejected(Byte skill)
    {
        if (_awaitingSkill == 0 || skill != _awaitingSkill)
        {
            return;
        }

        _awaitingSkill = 0;
        Until = 0;
    }
}

/// <summary>
/// 자기 효과 기술(반사 처치)의 예상 쿨다운. 보내는 순간 미리 걸고(결과 전에 다시 보내지 않게) 결과에 맞춰 고친다. 클라이언트·봇 공용.
/// EffectStart 를 받으면 받은 시각부터 다시 센다: 서버는 처리한 때부터 세므로 보낸 시각으로 세면 다음 요청 지연이 짧을 때 서버보다 먼저 끝난다.
/// 거절이면 서버는 그 요청의 쿨다운을 쓰지 않았다: Cooldown 거절은
/// <see cref="RetryAfterCooldown"/> 뒤 다시 보내고(되돌리면 매 프레임 다시 보내고, 그대로 두면 쿨다운 하나만큼 밀린다), 다른 거절은 보내기 전 값으로 되돌린다.
/// </summary>
public sealed class SelfSkillCooldown
{
    public const Byte RejectCooldown = (Byte)AttackReject.Cooldown;

    /// <summary>초. 매 프레임 다시 보내지 않을 만큼, 서버가 끝난 뒤 오래 기다리지 않을 만큼.</summary>
    public const double RetryAfterCooldown = 0.5;

    // 보냈지만 아직 결과(EffectStart·거절)를 못 받은 자기 효과 기술(0 = 없음)
    private Byte _pendingSkill;
    private Int32 _pendingSlot = -1;
    private double _readyBefore;
    private double _pendingCooldown;

    /// <summary>시전 중이면 서버가 Casting 으로 거절한다.</summary>
    public static bool CanSend(bool isCasting, double now, double readyAt) => !isCasting && now >= readyAt;

    /// <summary>그 칸의 새 예상 쿨다운을 돌려준다. 거절되면 되돌릴 값으로 지금 readyAt 을 기억한다.</summary>
    public double OnSent(Byte skill, Int32 slot, double readyAt, double now, double cooldown)
    {
        _pendingSkill = skill;
        _pendingSlot = slot;
        _readyBefore = readyAt;
        _pendingCooldown = cooldown;
        return now + cooldown;
    }

    /// <summary>now = 받은 시각. 보내지 않은 켜짐이면 null(봇은 null 이 아닌 것을 "켠 수"로 센다).</summary>
    public (Int32 Slot, double ReadyAt)? OnEffectStart(Byte skill, double now)
    {
        if (_pendingSkill == 0 || skill != _pendingSkill)
        {
            return null;
        }

        var slot = _pendingSlot;
        _pendingSkill = 0;
        _pendingSlot = -1;
        return (slot, now + _pendingCooldown);
    }

    /// <summary>now = 받은 시각. 상관없는 거절이면 null.</summary>
    public (Int32 Slot, double ReadyAt)? OnRejected(Byte skill, Byte reason, double now)
    {
        if (_pendingSkill == 0 || skill != _pendingSkill)
        {
            return null;
        }

        var slot = _pendingSlot;
        _pendingSkill = 0;
        _pendingSlot = -1;
        return reason == RejectCooldown ? (slot, now + RetryAfterCooldown) : (slot, _readyBefore);
    }
}

/// <summary>
/// 일반 기술의 예상 쿨다운은 보낸 시각부터 센다: 결과 통지가 기술 모양마다 달라 확정 시각으로 다시 세지 않는다(<see cref="SelfSkillCooldown"/>과 다른 점).
/// 그래서 이번 요청 지연이 앞 요청보다 짧으면 서버가 Cooldown 으로 거절한다. 서버는 그 요청의 쿨다운을 쓰지 않았고 남은 쿨다운은 두 지연의 차이(수십 ms)뿐이라
/// <see cref="RetryAfterCooldown"/> 뒤에 다시 보낸다: 그대로 두면 그 공격이 쿨다운 하나 내내 버려지고, 되돌리면 매 프레임 다시 보낸다.
/// 다른 거절(사거리 밖 등)은 쿨다운을 그대로 둔다(매 프레임 다시 보내지 않게).
/// </summary>
public static class AttackCooldown
{
    /// <summary>초. 존 틱 한 번: 매 프레임은 아니고 가장 짧은 쿨다운(베기 0.6초)보다 훨씬 짧다(재현에서 0.1초는 50번 중 45번, 0.05초는 47번).</summary>
    public const double RetryAfterCooldown = 0.05;

    public static double OnSent(double now, double cooldown) => now + cooldown;

    /// <summary>
    /// now = 받은 시각. 일반 기술의 Cooldown 거절만 값을 돌려주고, 자기 효과 기술(<see cref="SelfSkillCooldown"/>이 맡는다)·이 직업에 없는 기술은 null.
    /// </summary>
    public static (Int32 Slot, double ReadyAt)? OnRejected(IReadOnlyList<SkillSpec> skills,
        IReadOnlyList<double> readyTimes, Byte skill, Byte reason, double now)
    {
        if (reason != SelfSkillCooldown.RejectCooldown)
        {
            return null;
        }

        for (var slot = 0; slot < skills.Count; ++slot)
        {
            if (skills[slot].Id == skill)
            {
                return skills[slot].IsSelf ? null : (slot, Math.Min(readyTimes[slot], now + RetryAfterCooldown));
            }
        }

        return null;
    }
}

/// <summary>
/// 화면 동기 측정: 남의 공격 결과(Z2CAttackNotify) 전에 그 예고(Z2CSkillNotify CastStart·Launch)를 받았나, 얼마나 먼저였나. 예고 하나는 공격 한 번에만 짝짓는다.
/// Launch(투사체) = 결과 하나: 같은 대상의 Launch 중 예상 도착(받은 시각 + 비행 시간)이 결과 시각에 가장 가까운 것을 쓴다(가장 이른 것을 고르면
/// 결과 없는 Launch 가 다음 결과를 가져간다). CastStart(범위) = 결과 여럿:
/// 경계 너머 대상 결과만 몇 틱 늦어 첫 결과에서 <see cref="SameCastWindow"/> 안까지 같은 시전으로 본다.
/// 결과가 끝내 오지 않은 예고(대상이 먼저 죽음, 관찰자가 Near 밖, 경계 타격 버림, 모두 피한 시전)는 시간으로 지운다. 클라이언트·봇 공용.
/// </summary>
public sealed class SkillWarnings
{
    /// <summary>초. 시전 시간 상한보다 넉넉하다.</summary>
    public const double MaxLead = 5.0;

    /// <summary>
    /// 초. 서버는 도착 뒤 첫 존 틱(50ms)에, 경계 너머 대상은 3~4틱 더 늦게 깎는다. 결과 없는 Launch 를 지우는 시한일 뿐 짝짓기 조건이 아니다:
    /// 결과는 제 예상 도착 뒤에 오고, 최대 비행(마력탄 약 0.61초)이 쿨다운(1초)보다 짧아 앞 Launch 의 예상 도착이 늘 더 이르므로 가장 가까운 것이 제 짝이다.
    /// </summary>
    public const double LaunchGrace = 0.5;

    /// <summary>초. 경계 너머 결과(약 3~4틱 늦음)를 덮고 가장 짧은 범위 쿨다운(4초)보다 훨씬 짧다.</summary>
    public const double SameCastWindow = 0.5;

    /// <summary>초.</summary>
    public const double PruneInterval = 1.0;

    // (시전자, 기술) -> 예고. 범위 기술은 늘 하나(새 CastStart 가 바꾼다), 투사체는 날아가는 수만큼.
    private readonly Dictionary<(Int64 Caster, Byte Skill), List<Warning>> _warnings = [];
    private double _nextPruneAt;

    // HasManyResults = 시전(결과 여럿). 투사체는 Target·ArriveAt(예상 도착)을 쓴다.
    private record struct Warning(double At, bool HasManyResults, double FirstResultAt, Int64 Target, double ArriveAt)
    {
        // 이 예고로 더 짝지을 결과가 없다(시간이 지나 다음 결과도 예고 없음으로 판정될 것).
        public readonly bool IsStale(double now) =>
            !HasManyResults ? now > ArriveAt + LaunchGrace
            : FirstResultAt < 0 ? now - At >= MaxLead : now - FirstResultAt > SameCastWindow;
    }

    /// <summary>테스트용.</summary>
    public Int32 Count => _warnings.Values.Sum(warnings => warnings.Count);

    /// <summary>durationMs 는 통지 그대로(Launch 는 비행 시간).</summary>
    public void OnNotify(Int64 caster, Byte skill, Int64 target, SkillPhase phase, Int32 durationMs, double now)
    {
        Prune(now);
        var key = (caster, skill);
        switch (phase)
        {
            case SkillPhase.CastStart:
                _warnings[key] = [new Warning(now, HasManyResults: true, FirstResultAt: -1, target, ArriveAt: 0)];
                break;
            case SkillPhase.Launch:
                if (!_warnings.TryGetValue(key, out var warnings))
                {
                    warnings = [];
                    _warnings[key] = warnings;
                }

                warnings.Add(new Warning(now, HasManyResults: false, FirstResultAt: -1, target,
                    ArriveAt: now + (durationMs / SkillSpec.MsPerSecond)));
                break;
            case SkillPhase.CastCancel:
                _warnings.Remove(key);
                break;
        }
    }

    /// <summary>예고를 먼저 받았으면 몇 초 먼저였는지, 아니면 null.</summary>
    public double? OnResult(Int64 caster, Byte skill, Int64 target, double now)
    {
        Prune(now);
        var key = (caster, skill);
        if (!_warnings.TryGetValue(key, out var warnings))
        {
            return null;
        }

        if (warnings.Count > 0 && warnings[0].HasManyResults)
        {
            return OnCastResult(key, warnings, now);
        }

        warnings.RemoveAll(warning => warning.IsStale(now));
        var best = -1;
        for (var i = 0; i < warnings.Count; ++i)
        {
            if (warnings[i].Target == target
                && (best < 0 || Math.Abs(now - warnings[i].ArriveAt) < Math.Abs(now - warnings[best].ArriveAt)))
            {
                best = i;
            }
        }

        double? lead = null;
        if (best >= 0)
        {
            lead = now - warnings[best].At;
            warnings.RemoveAt(best);
        }

        if (warnings.Count == 0)
        {
            _warnings.Remove(key);
        }

        return lead;
    }

    private double? OnCastResult((Int64, Byte) key, List<Warning> warnings, double now)
    {
        var warning = warnings[0];
        var lead = now - warning.At;
        if (warning.FirstResultAt < 0)
        {
            if (lead >= MaxLead)
            {
                _warnings.Remove(key);
                return null;
            }

            warnings[0] = warning with { FirstResultAt = now };
            return lead;
        }

        if (now - warning.FirstResultAt <= SameCastWindow)
        {
            return lead;
        }

        // 같은 시전의 결과가 아니다 -- 이 결과는 예고 없이 온 것
        _warnings.Remove(key);
        return null;
    }

    private void Prune(double now)
    {
        if (now < _nextPruneAt)
        {
            return;
        }

        _nextPruneAt = now + PruneInterval;
        List<(Int64, Byte)>? emptyKeys = null;
        foreach (var (key, warnings) in _warnings)
        {
            warnings.RemoveAll(warning => warning.IsStale(now));
            if (warnings.Count == 0)
            {
                (emptyKeys ??= []).Add(key);
            }
        }

        foreach (var key in emptyKeys ?? [])
        {
            _warnings.Remove(key);
        }
    }
}

/// <summary>
/// 봇(StressBot)이 대상 하나에게 쓸 기술을 고른다. BotServer <c>BotBrain::PickSkill</c>과 같은 규칙이다(위에서부터).
/// 1. 자기 효과 기술(반사 처치·점멸, 피해 없음)·쿨다운 중·MP 가 모자란 기술·(막 걸었으면) 시전 기술은 뺀다.
/// 2. 대상 0 + 대상 쪽 방향으로 보냈을 때 닿는 기술만(<see cref="SkillSpec.CanReachAimedAt"/>, 클라이언트 자동 공격과 같은 기준).
/// 3. 기본 공격 연타 한 바퀴(basic_skills 수만큼) 뒤면 퀵슬롯 기술 하나: 한 번 쓸 때 피해(피해 x 타격 수)가 큰 것, 같으면 classes.csv 순서.
/// 4. 아니면 기본 공격을 연타 순서로: 다음 단계(친 수 % 단계 수)부터 한 바퀴 돌며 처음 쓸 수 있는 것(기사 1 -> 8 -> 9).
/// 5. 기본 공격이 닿지 않거나 모두 쿨다운이면 퀵슬롯 기술.
/// </summary>
public static class SkillPicker
{
    /// <summary>
    /// <paramref name="skills"/> = <see cref="ClassSpec.Skills"/>(앞 <paramref name="basicCount"/>개가 기본 공격),
    /// <paramref name="readyTimes"/>는 같은 번호의 예상 쿨다운 끝(초). <paramref name="basicsSinceQuick"/> = 마지막 퀵슬롯 기술 뒤에
    /// 친 기본 공격 수(부르는 쪽이 센다): 연타 다음 단계와 퀵슬롯 차례를 정한다. 쓸 기술의 번호, 없으면 -1.
    /// </summary>
    public static Int32 Pick(IReadOnlyList<SkillSpec> skills, Int32 basicCount, IReadOnlyList<double> readyTimes,
        double now, float distance, float slack, Int32 mp, bool isStanding, Int32 basicsSinceQuick,
        bool canUseQuick = true)
    {
        bool IsUsable(Int32 index) =>
            IsUsableSkill(skills[index], readyTimes[index], now, distance, slack, mp, isStanding);
        var bestQuick = -1;
        for (var index = basicCount; canUseQuick && index < skills.Count; index++)
        {
            var isStronger = bestQuick < 0 || DamagePerUse(skills[index]) > DamagePerUse(skills[bestQuick]);
            bestQuick = isStronger && IsUsable(index) ? index : bestQuick;
        }

        if (bestQuick >= 0 && basicsSinceQuick >= basicCount)
        {
            return bestQuick;
        }

        for (var step = 0; step < basicCount; step++)
        {
            var index = (basicsSinceQuick + step) % basicCount;
            if (IsUsable(index))
            {
                return index;
            }
        }

        return bestQuick;
    }

    private static bool IsUsableSkill(SkillSpec skill, double readyAt, double now, float distance, float slack,
        Int32 mp, bool isStanding)
    {
        return !skill.IsSelf && now >= readyAt && skill.MpCost <= mp && (skill.CastMs == 0 || isStanding)
            && skill.CanReachAimedAt(distance, slack);
    }

    // 대상 하나가 받는 피해. 여러 대상·여러 개 투사체는 대상 하나만 보고 고르므로 세지 않는다.
    private static Int64 DamagePerUse(SkillSpec skill) =>
        (Int64)skill.Damage * Math.Max(1, skill.HitTimesMs?.Count ?? 1);
}
