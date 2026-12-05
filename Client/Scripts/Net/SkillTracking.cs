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
/// 화면 동기 측정: 남의 공격 결과(Z2CAttackNotify)가 오기 전에 그 공격의 예고(Z2CSkillNotify CastStart·Launch)를 먼저 받았나, 얼마나
/// 먼저였나. 클라이언트·봇이 같이 쓴다. <b>예고 하나는 공격 한 번에만 짝짓는다</b>(리뷰 R4 -- 전에는 시전자·기술로만 적어 두고 5초 동안
/// 다시 써서, 출발을 한 번 받고 결과를 두 번 받으면 둘 다 예고된 것으로 세고 둘째의 선행 시간이 부풀었다).
/// <list type="bullet">
/// <item>Launch(한 대상 투사체) = 결과 하나. (시전자, 기술)마다 받은 순서대로 줄을 세우고 결과마다 맨 앞 것을 쓰고 지운다(리뷰 R1 --
///   전에는 하나만 들어 같은 기술 투사체 둘이 결과보다 먼저 날아가면 뒤 Launch 가 앞을 덮어 둘째 결과가 예고 없음이 됐다).</item>
/// <item>CastStart(범위 기술) = 같은 시전의 결과 여럿. 시전 결과는 서버 한 틱에 같이 나오고, 경계 너머 대상의 결과만 몇 틱 늦으므로
///   첫 결과에서 <see cref="SameCastWindow"/> 안의 결과까지 같은 시전으로 본다(같은 범위 기술의 다음 시전은 쿨다운 4초 이상 뒤).</item>
/// </list>
/// 결과가 끝내 오지 않은 예고(대상이 먼저 죽은 Launch, 모두 피한 시전, 사라진 시전자)는 <see cref="PruneInterval"/>마다 시간으로 지운다(리뷰 C1-06).
/// </summary>
public sealed class SkillWarnings
{
    /// <summary>예고를 받고 이만큼 지나도 결과가 없으면 버린다(초). 시전·비행 시간 상한보다 넉넉하다.</summary>
    public const double MaxLead = 5.0;

    /// <summary>범위 기술 한 번의 결과로 묶는 폭(초). 경계 너머 결과(약 3~4틱 늦음)를 덮고 가장 짧은 범위 쿨다운(4초)보다 훨씬 짧다.</summary>
    public const double SameCastWindow = 0.5;

    /// <summary>묵은 예고를 지우는 주기(초).</summary>
    public const double PruneInterval = 1.0;

    // (시전자, 기술) -> 받은 순서대로의 예고. 범위 기술은 늘 하나(새 CastStart 가 바꾼다), 투사체는 날아가는 수만큼.
    private readonly Dictionary<(long Caster, byte Skill), List<Warning>> warnings_ = [];
    private double nextPruneAt_;

    private record struct Warning(double At, bool ManyResults, double FirstResultAt)
    {
        // 이 예고로 더 짝지을 결과가 없다(시간이 지나 다음 결과도 예고 없음으로 판정될 것).
        public readonly bool IsStale(double now) =>
            FirstResultAt < 0 ? now - At >= MaxLead : now - FirstResultAt > SameCastWindow;
    }

    /// <summary>들고 있는 예고 수(테스트용).</summary>
    public int Count => warnings_.Values.Sum(list => list.Count);

    /// <summary>남의 시전·투사체 통지 하나.</summary>
    public void OnNotify(long caster, byte skill, SkillPhase phase, double now)
    {
        Prune(now);
        var key = (caster, skill);
        switch (phase)
        {
            case SkillPhase.CastStart:
                warnings_[key] = [new Warning(now, ManyResults: true, FirstResultAt: -1)];
                break;
            case SkillPhase.Launch:
                if (!warnings_.TryGetValue(key, out var list))
                {
                    list = [];
                    warnings_[key] = list;
                }

                list.Add(new Warning(now, ManyResults: false, FirstResultAt: -1));
                break;
            case SkillPhase.CastCancel:
                warnings_.Remove(key);
                break;
        }
    }

    /// <summary>남의 공격 결과 하나. 그 공격의 예고를 먼저 받았으면 몇 초 먼저였는지, 아니면 null.</summary>
    public double? OnResult(long caster, byte skill, double now)
    {
        Prune(now);
        var key = (caster, skill);
        if (!warnings_.TryGetValue(key, out var list))
        {
            return null;
        }

        // 맨 앞부터 MaxLead 가 지난 Launch 는 짝이 끝내 안 온 것 -- 버린다.
        while (list.Count > 0 && !list[0].ManyResults && now - list[0].At >= MaxLead)
        {
            list.RemoveAt(0);
        }

        if (list.Count == 0)
        {
            warnings_.Remove(key);
            return null;
        }

        var warning = list[0];
        var lead = now - warning.At;
        if (!warning.ManyResults)
        {
            list.RemoveAt(0);
            if (list.Count == 0)
            {
                warnings_.Remove(key);
            }

            return lead;
        }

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
