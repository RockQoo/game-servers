namespace GameClient.Net;

/// <summary>
/// 내 시전 중 표시. 클라이언트·봇이 같이 쓴다(Godot 을 모르는 코드). 시전 기술을 보내는 순간 미리 막아(서버 시전 통지가 오기 전에
/// 다른 기술을 보내지 않게) 두고, 서버 통지(CastStart·CastCancel)로 맞춘다. 서버가 그 기술을 거절하면 CastStart 가 오지 않으므로
/// 미리 막은 것을 푼다(리뷰 C1-05 -- 전에는 거절돼도 시전 시간만큼 서서 기다렸다).
/// </summary>
public sealed class CastLock
{
    private byte awaitingSkill_;   // 보냈지만 아직 CastStart 를 못 받은 시전 기술(0 = 없음)

    /// <summary>시전이 끝나는 시각(초). 이 전엔 기술을 보내지 않는다.</summary>
    public double Until { get; private set; }

    public bool IsCasting(double now) => now < Until;

    /// <summary>기술을 보냈다. 시전 기술이면 서버 통지 전까지 미리 막는다.</summary>
    public void OnSent(SkillSpec skill, double now)
    {
        if (skill.CastMs <= 0)
        {
            return;
        }

        awaitingSkill_ = skill.Id;
        Until = now + (skill.CastMs / 1000.0);
    }

    /// <summary>내 시전이 시작됐다(서버 통지). 끝나는 시각을 서버 값으로 맞춘다.</summary>
    public void OnCastStart(int durationMs, double now)
    {
        awaitingSkill_ = 0;
        Until = now + (durationMs / 1000.0);
    }

    /// <summary>내 시전이 취소됐다(서버 통지).</summary>
    public void OnCastCancel()
    {
        awaitingSkill_ = 0;
        Until = 0;
    }

    /// <summary>서버가 기술을 거절했다(Z2CAttackRejected). 미리 막아 둔 그 시전 기술이면 풀고 true.</summary>
    public bool OnRejected(byte skill)
    {
        if (awaitingSkill_ == 0 || skill != awaitingSkill_)
        {
            return false;
        }

        awaitingSkill_ = 0;
        Until = 0;
        return true;
    }
}

/// <summary>
/// 자기 효과 기술(반사 처치)의 예상 쿨다운. 클라이언트·봇이 같이 쓴다. 보내는 순간 쿨다운을 미리 걸어(결과 전에 다시 보내지 않게) 두고,
/// 결과에 맞춰 고친다(리뷰 R4·C1-04, 2차 리뷰 C1-03).
/// <list type="bullet">
/// <item>켜졌다는 통지(EffectStart)가 오면 확정하고 쿨다운을 <b>받은 시각</b>부터 다시 센다. 서버는 요청을 처리한 때부터 세므로 보낸 시각으로
///   세면 다음 요청의 지연이 이번보다 짧을 때 서버보다 먼저 끝난다. 받은 시각은 서버 시작 + 내려오는 지연이라 서버보다 먼저 끝나지 않는다.</item>
/// <item>Cooldown 거절은 서버가 아직 쿨다운이란 뜻이다(통지를 못 받았거나 시계가 어긋남). 서버는 그 요청의 쿨다운을 쓰지 않았으므로
///   <see cref="RetryAfterCooldown"/> 뒤에 다시 보낸다 -- 되돌리면 매 프레임 다시 보내고, 그대로 두면 다음 시도가 쿨다운 하나만큼 밀린다(실효 약 60초).</item>
/// <item>다른 거절(시전 중·쓰러짐 등)은 서버가 쿨다운을 쓰지 않았으므로 보내기 전 값으로 되돌린다.</item>
/// </list>
/// </summary>
public sealed class SelfSkillCooldown
{
    /// <summary>서버 <c>Common::EAttackReject::Cooldown</c>.</summary>
    public const byte RejectCooldown = (byte)AttackReject.Cooldown;

    /// <summary>Cooldown 거절 뒤 다시 보내기까지(초). 매 프레임 다시 보내지 않을 만큼, 서버가 끝난 뒤 오래 기다리지 않을 만큼.</summary>
    public const double RetryAfterCooldown = 0.5;

    private byte pendingSkill_;   // 보냈지만 아직 결과(EffectStart·거절)를 못 받은 자기 효과 기술(0 = 없음)
    private int pendingSlot_ = -1;
    private double readyBefore_;
    private double pendingCooldown_;

    /// <summary>보내도 되나: 시전 중이 아니고(서버가 Casting 으로 거절한다) 쿨다운이 끝났다.</summary>
    public static bool CanSend(bool casting, double now, double readyAt) => !casting && now >= readyAt;

    /// <summary>보냈다. 그 칸의 새 예상 쿨다운(now + cooldown)을 돌려준다. 거절되면 되돌릴 값으로 지금 값(readyAt)을 기억한다.</summary>
    public double OnSent(byte skill, int slot, double readyAt, double now, double cooldown)
    {
        pendingSkill_ = skill;
        pendingSlot_ = slot;
        readyBefore_ = readyAt;
        pendingCooldown_ = cooldown;
        return now + cooldown;
    }

    /// <summary>
    /// 내 자기 효과가 켜졌다(서버 통지, now = 받은 시각). 보낸 그 기술이면 확정하고 고칠 (칸, 받은 시각 + 쿨다운)을 돌려준다(봇은 이것을 "켠 수"로 센다).
    /// 보내지 않은 켜짐이면 null.
    /// </summary>
    public (int Slot, double ReadyAt)? OnEffectStart(byte skill, double now)
    {
        if (pendingSkill_ == 0 || skill != pendingSkill_)
        {
            return null;
        }

        var slot = pendingSlot_;
        pendingSkill_ = 0;
        pendingSlot_ = -1;
        return (slot, now + pendingCooldown_);
    }

    /// <summary>
    /// 서버가 기술을 거절했다(now = 받은 시각). 보낸 그 자기 효과 기술이면 고칠 (칸, 쿨다운)을 돌려준다: Cooldown 거절은 now + <see cref="RetryAfterCooldown"/>,
    /// 그 밖은 보내기 전 값. 상관없는 거절이면 null.
    /// </summary>
    public (int Slot, double ReadyAt)? OnRejected(byte skill, byte reason, double now)
    {
        if (pendingSkill_ == 0 || skill != pendingSkill_)
        {
            return null;
        }

        var slot = pendingSlot_;
        pendingSkill_ = 0;
        pendingSlot_ = -1;
        return reason == RejectCooldown ? (slot, now + RetryAfterCooldown) : (slot, readyBefore_);
    }
}

/// <summary>
/// 일반 기술(자기 효과가 아닌 것: 베기·마력탄·범위 기술)의 예상 쿨다운. 클라이언트·봇이 같이 쓴다. 보내는 순간 보낸 시각 + 쿨다운을 건다
/// (결과 통지가 기술 모양마다 달라 확정 시각으로 다시 세지 않는다 -- <see cref="SelfSkillCooldown"/>과 다른 점).
/// <para>
/// 서버는 받아 처리한 시각부터 세므로 이번 요청의 지연이 앞 요청보다 짧으면 서버가 아직 쿨다운이라 Cooldown 으로 거절한다(3차 리뷰 C1-01).
/// 서버는 그 요청의 쿨다운을 쓰지 않았고 남은 쿨다운은 두 지연의 차이(수십 ms)뿐이므로 <see cref="RetryAfterCooldown"/> 뒤에 다시 보낸다 --
/// 그대로 두면 그 공격이 쿨다운 하나 내내 버려지고(흔들리는 지연 30초 재현: 50번 중 39번만 들어감, 고친 뒤 47번), 되돌리면 매 프레임 다시 보낸다.
/// 다른 거절(사거리 밖·대상 없음 등)은 지금처럼 쿨다운을 그대로 둔다(매 프레임 다시 보내지 않게).
/// </para>
/// </summary>
public static class AttackCooldown
{
    /// <summary>Cooldown 거절 뒤 다시 보내기까지(초). 존 틱 한 번(50ms) -- 매 프레임은 아니고, 가장 짧은 쿨다운(베기 0.6초)보다 훨씬 짧다. 남은 서버 쿨다운은 두 지연의 차이라 대개 이보다 짧다(재현에서 0.1초는 50번 중 45번, 0.05초는 47번).</summary>
    public const double RetryAfterCooldown = 0.05;

    /// <summary>보냈다. 그 칸의 새 예상 쿨다운.</summary>
    public static double OnSent(double now, double cooldown) => now + cooldown;

    /// <summary>
    /// 서버가 기술을 거절했다(now = 받은 시각). 일반 기술의 Cooldown 거절이면 고칠 (칸, min(지금 값, now + <see cref="RetryAfterCooldown"/>)),
    /// 그 밖(다른 이유, 자기 효과 기술 -- <see cref="SelfSkillCooldown"/>이 맡는다 -- , 이 직업에 없는 기술)은 null.
    /// </summary>
    public static (int Slot, double ReadyAt)? OnRejected(IReadOnlyList<SkillSpec> skills, IReadOnlyList<double> readyAt, byte skill, byte reason, double now)
    {
        if (reason != SelfSkillCooldown.RejectCooldown)
        {
            return null;
        }

        for (var slot = 0; slot < skills.Count; ++slot)
        {
            if (skills[slot].Id == skill)
            {
                return skills[slot].IsSelf ? null : (slot, Math.Min(readyAt[slot], now + RetryAfterCooldown));
            }
        }

        return null;
    }
}

/// <summary>
/// 화면 동기 측정: 남의 공격 결과(Z2CAttackNotify)가 오기 전에 그 공격의 예고(Z2CSkillNotify CastStart·Launch)를 먼저 받았나, 얼마나
/// 먼저였나. 클라이언트·봇이 같이 쓴다. <b>예고 하나는 공격 한 번에만 짝짓는다</b>(리뷰 R4 -- 전에는 시전자·기술로만 적어 두고 5초 동안
/// 다시 써서, 출발을 한 번 받고 결과를 두 번 받으면 둘 다 예고된 것으로 세고 둘째의 선행 시간이 부풀었다).
/// <list type="bullet">
/// <item>Launch(한 대상 투사체) = 결과 하나. Launch 마다 대상과 예상 도착(받은 시각 + 비행 시간)을 적어 두고, 결과마다 <b>같은 대상</b>의
///   Launch 중 예상 도착이 결과 시각에 가장 가까운 것(|결과 시각 - 예상 도착| 최소)을 쓰고 지운다(리뷰 C1-01 -- 가장 이른 것을 고르던 때는
///   결과 없는 Launch 가 아직 남아 있으면 다음 Launch 의 결과를 가져가 선행 시간이 약 1초 부풀었다). 예상 도착 + <see cref="LaunchGrace"/>가 지난 Launch 는 결과가 끝내 안 온 것(대상이
///   먼저 죽음, 관찰자가 대상 Near 밖, 경계 타격 버림)이라 버린다(리뷰 C1-02·R2 -- 받은 순서 줄이던 때는 이런 Launch 하나가 맨 앞에 남아
///   뒤 결과가 모두 한 발씩 밀렸다). 같은 기술 투사체 둘이 같이 날아가도(리뷰 R1), 비행 시간이 달라 결과 순서가 뒤집혀도 제 짝을 찾는다.</item>
/// <item>CastStart(범위 기술) = 같은 시전의 결과 여럿. 시전 결과는 서버 한 틱에 같이 나오고, 경계 너머 대상의 결과만 몇 틱 늦으므로
///   첫 결과에서 <see cref="SameCastWindow"/> 안의 결과까지 같은 시전으로 본다(같은 범위 기술의 다음 시전은 쿨다운 4초 이상 뒤).</item>
/// </list>
/// 결과가 끝내 오지 않은 예고(대상이 먼저 죽은 Launch, 모두 피한 시전, 사라진 시전자)는 <see cref="PruneInterval"/>마다 시간으로 지운다(리뷰 C1-06).
/// </summary>
public sealed class SkillWarnings
{
    /// <summary>시전 예고를 받고 이만큼 지나도 결과가 없으면 버린다(초). 시전 시간 상한보다 넉넉하다.</summary>
    public const double MaxLead = 5.0;

    /// <summary>
    /// 투사체 결과가 예상 도착보다 늦어도 되는 폭(초). 서버는 도착 시각 뒤 첫 존 틱(50ms)에 깎고, 경계 너머 대상은 3~4틱 더 늦다.
    /// 결과 없는 Launch 를 지우는 시한일 뿐 짝짓기가 맞는 조건은 아니다: 결과는 제 예상 도착 뒤에 오므로(그 차이 d >= 0), 앞 Launch 의
    /// 예상 도착이 제 예상 도착보다 이르면 앞 것과의 차이는 늘 d 보다 커서 가장 가까운 것이 제 짝이다. 같은 기술의 다음 Launch 는 쿨다운
    /// 뒤라 최대 비행(마력탄 (20 + 1.5 + 3) / 40 = 약 0.61초)이 쿨다운(1초)보다 짧으면 앞 Launch 의 예상 도착이 늘 더 이르다.
    /// </summary>
    public const double LaunchGrace = 0.5;

    /// <summary>범위 기술 한 번의 결과로 묶는 폭(초). 경계 너머 결과(약 3~4틱 늦음)를 덮고 가장 짧은 범위 쿨다운(4초)보다 훨씬 짧다.</summary>
    public const double SameCastWindow = 0.5;

    /// <summary>묵은 예고를 지우는 주기(초).</summary>
    public const double PruneInterval = 1.0;

    // (시전자, 기술) -> 예고. 범위 기술은 늘 하나(새 CastStart 가 바꾼다), 투사체는 날아가는 수만큼.
    private readonly Dictionary<(long Caster, byte Skill), List<Warning>> warnings_ = [];
    private double nextPruneAt_;

    // ManyResults = 시전(결과 여럿). 투사체는 Target·ArriveAt(예상 도착)을 쓴다.
    private record struct Warning(double At, bool ManyResults, double FirstResultAt, long Target, double ArriveAt)
    {
        // 이 예고로 더 짝지을 결과가 없다(시간이 지나 다음 결과도 예고 없음으로 판정될 것).
        public readonly bool IsStale(double now) =>
            !ManyResults ? now > ArriveAt + LaunchGrace
            : FirstResultAt < 0 ? now - At >= MaxLead : now - FirstResultAt > SameCastWindow;
    }

    /// <summary>들고 있는 예고 수(테스트용).</summary>
    public int Count => warnings_.Values.Sum(list => list.Count);

    /// <summary>남의 시전·투사체 통지 하나. durationMs 는 통지 그대로(Launch 는 비행 시간).</summary>
    public void OnNotify(long caster, byte skill, long target, SkillPhase phase, int durationMs, double now)
    {
        Prune(now);
        var key = (caster, skill);
        switch (phase)
        {
            case SkillPhase.CastStart:
                warnings_[key] = [new Warning(now, ManyResults: true, FirstResultAt: -1, target, ArriveAt: 0)];
                break;
            case SkillPhase.Launch:
                if (!warnings_.TryGetValue(key, out var list))
                {
                    list = [];
                    warnings_[key] = list;
                }

                list.Add(new Warning(now, ManyResults: false, FirstResultAt: -1, target, ArriveAt: now + (durationMs / 1000.0)));
                break;
            case SkillPhase.CastCancel:
                warnings_.Remove(key);
                break;
        }
    }

    /// <summary>남의 공격 결과 하나. 그 공격의 예고를 먼저 받았으면 몇 초 먼저였는지, 아니면 null.</summary>
    public double? OnResult(long caster, byte skill, long target, double now)
    {
        Prune(now);
        var key = (caster, skill);
        if (!warnings_.TryGetValue(key, out var list))
        {
            return null;
        }

        if (list.Count > 0 && list[0].ManyResults)
        {
            return OnCastResult(key, list, now);
        }

        // 투사체: 결과가 끝내 안 온 것을 버리고, 같은 대상 중 예상 도착이 결과 시각에 가장 가까운 것.
        list.RemoveAll(warning => warning.IsStale(now));
        var best = -1;
        for (var i = 0; i < list.Count; ++i)
        {
            if (list[i].Target == target && (best < 0 || Math.Abs(now - list[i].ArriveAt) < Math.Abs(now - list[best].ArriveAt)))
            {
                best = i;
            }
        }

        double? lead = null;
        if (best >= 0)
        {
            lead = now - list[best].At;
            list.RemoveAt(best);
        }

        if (list.Count == 0)
        {
            warnings_.Remove(key);
        }

        return lead;
    }

    private double? OnCastResult((long, byte) key, List<Warning> list, double now)
    {
        var warning = list[0];
        var lead = now - warning.At;
        if (warning.FirstResultAt < 0)
        {
            if (lead >= MaxLead)
            {
                warnings_.Remove(key);
                return null;
            }

            list[0] = warning with { FirstResultAt = now };
            return lead;
        }

        if (now - warning.FirstResultAt <= SameCastWindow)
        {
            return lead;
        }

        warnings_.Remove(key);   // 같은 시전의 결과가 아니다 -- 이 결과는 예고 없이 온 것
        return null;
    }

    private void Prune(double now)
    {
        if (now < nextPruneAt_)
        {
            return;
        }

        nextPruneAt_ = now + PruneInterval;
        List<(long, byte)>? empty = null;
        foreach (var (key, list) in warnings_)
        {
            list.RemoveAll(warning => warning.IsStale(now));
            if (list.Count == 0)
            {
                (empty ??= []).Add(key);
            }
        }

        foreach (var key in empty ?? [])
        {
            warnings_.Remove(key);
        }
    }
}
