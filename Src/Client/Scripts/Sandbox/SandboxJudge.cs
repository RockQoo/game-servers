using Godot;

namespace GameClient.Sandbox;

/// <summary>판정 결과 하나. Target = 허수아비 번호.</summary>
public readonly record struct SandboxHit(Int32 Target, Int32 Damage, float Knockback, Vector3 From, float HitStop,
    float Shake);

/// <summary>
/// 서버 판정 자리(가짜 서버). 화면 연출은 판정하지 않고 여기서 나온 결과만 보여 준다 -- 나중에 이 자리를 진짜 서버 통지로 바꾼다.
/// 결과는 왕복 지연(Latency)만큼 늦게 나온다: 지연 0 에서만 좋은 타격감인지 확인하려고.
/// 대상 위치는 판정 순간 값이다(서버가 그 틱에 아는 위치). 모든 대상의 반지름은 같다.
/// </summary>
public sealed class SandboxJudge
{
    private const float MinLengthSquared = 0.0001f;
    // 끌어당기기는 중심에서 이만큼 떨어진 곳에 멈춘다(m)
    private const float PullStopMeters = 0.8f;

    private readonly List<(double Due, SandboxHit Hit)> _pendingHits = [];
    private readonly List<(double JudgeAt, SandboxCast Cast, Action<Int32> OnJudged)> _areas = [];

    public double Latency { get; set; }

    /// <summary>근접: 부채꼴 안 대상 전부. 맞은 수를 돌려준다.</summary>
    public Int32 Request(double now, SandboxSkill skill, bool isLastHit, Vector3 at, Vector3 forward,
        IReadOnlyList<Vector3> targets, float radius)
    {
        var hits = 0;
        for (var i = 0; i < targets.Count; i++)
        {
            var toTarget = targets[i] - at;
            toTarget.Y = 0;
            if (toTarget.Length() - radius > skill.Range)
            {
                continue;
            }

            if (skill.ArcDegrees < SandboxSkill.FullCircleDegrees && toTarget.LengthSquared() > MinLengthSquared
                && Mathf.RadToDeg(forward.AngleTo(toTarget.Normalized())) > skill.ArcDegrees / 2f)
            {
                continue;
            }

            hits++;
            _pendingHits.Add((now + Latency,
                new SandboxHit(i, skill.Damage, isLastHit ? skill.Knockback : 0f, at, skill.HitStop, skill.Shake)));
        }

        return hits;
    }

    /// <summary>
    /// 투사체: 쏜 순간의 대상 위치로 직선 폭·사거리를 보고, 닿는 시각(거리 / 속도) + 지연에 결과를 낸다(서버 투사체와 같은 셈).
    /// 관통이 아니면 가장 먼저 닿는 하나만. Reach = 화면의 투사체가 멈출 거리(빗나가면 null).
    /// </summary>
    public (float? Reach, Int32 Hits) RequestProjectile(double now, SandboxSkill skill, Vector3 at, Vector3 direction,
        IReadOnlyList<Vector3> targets, float radius)
    {
        var inLineTargets = new List<(Int32 Index, float Reach)>();
        for (var i = 0; i < targets.Count; i++)
        {
            var toTarget = targets[i] - at;
            toTarget.Y = 0;
            var along = toTarget.Dot(direction);
            if (along >= 0 && along - radius <= skill.Range
                && (toTarget - (direction * along)).Length() <= radius + skill.ProjectileWidth)
            {
                inLineTargets.Add((i, Math.Max(0f, along - radius)));
            }
        }

        if (inLineTargets.Count == 0)
        {
            return (null, 0);
        }

        inLineTargets.Sort((a, b) => a.Reach.CompareTo(b.Reach));
        var hitTargets = skill.IsPiercing ? inLineTargets : inLineTargets.GetRange(0, 1);
        foreach (var (index, reach) in hitTargets)
        {
            _pendingHits.Add((now + (reach / skill.ProjectileSpeed) + Latency,
                new SandboxHit(index, skill.Damage, skill.Knockback, at, skill.HitStop, skill.Shake)));
        }

        return (inLineTargets[0].Reach, hitTargets.Count);
    }

    /// <summary>
    /// 범위 마법: 터지는 시각(now + Delay)의 대상 위치로 판정한다(서버도 그 틱에 판정). 결과는 그 뒤 지연만큼 늦게 닿는다.
    /// 끌어당기기는 넉백을 음수(중심까지 남은 거리)로 실어 대상이 중심 쪽으로 밀리게 한다.
    /// </summary>
    public void RequestArea(double now, SandboxCast cast, Action<Int32> onJudged) =>
        _areas.Add((now + cast.Skill.Delay, cast, onJudged));

    /// <summary>
    /// 연쇄: 마우스 쪽(ArcDegrees 안, Range 안)에서 가장 가까운 대상 → 아직 안 맞은 대상 중 ChainRange 안 가장 가까운 대상으로 Count 번까지.
    /// 튈 때마다 ChainStep 초 늦고 피해는 ChainFalloff 배. 맞은 차례대로 대상 번호를 돌려준다(화면의 번개가 그 순서로 잇는다).
    /// </summary>
    public List<Int32> RequestChain(double now, SandboxSkill skill, Vector3 at, Vector3 forward,
        IReadOnlyList<Vector3> targets, float radius)
    {
        var orderedTargets = new List<Int32>();
        var first = Nearest(at, targets, orderedTargets, skill.Range + radius, i =>
        {
            var toTarget = targets[i] - at;
            toTarget.Y = 0;
            return toTarget.LengthSquared() < MinLengthSquared
                || Mathf.RadToDeg(forward.AngleTo(toTarget.Normalized())) <= skill.ArcDegrees / 2f;
        });
        var damage = (float)skill.Damage;
        for (var next = first; next >= 0 && orderedTargets.Count < skill.Count;
            next = Nearest(targets[orderedTargets[^1]], targets, orderedTargets, skill.ChainRange + radius, _ => true))
        {
            var from = orderedTargets.Count == 0 ? at : targets[orderedTargets[^1]];
            _pendingHits.Add((now + (orderedTargets.Count * skill.ChainStep) + Latency,
                new SandboxHit(next, Mathf.RoundToInt(damage), skill.Knockback, from, skill.HitStop, skill.Shake)));
            orderedTargets.Add(next);
            damage *= skill.ChainFalloff;
        }

        return orderedTargets;
    }

    public void Deliver(double now, IReadOnlyList<Vector3> targets, float radius, Action<SandboxHit> apply)
    {
        for (var i = 0; i < _areas.Count;)
        {
            var (judgeAt, cast, onJudged) = _areas[i];
            if (judgeAt > now)
            {
                i++;
                continue;
            }

            _areas.RemoveAt(i);
            var skill = cast.Skill;
            var from = skill.Area == SandboxArea.Circle ? cast.Center : cast.Origin;
            var hits = 0;
            for (var target = 0; target < targets.Count; target++)
            {
                if (!cast.Contains(targets[target], radius))
                {
                    continue;
                }

                hits++;
                var toCenter = from - targets[target];
                toCenter.Y = 0;
                var knockback = skill.IsPulling ? -Math.Max(0f, toCenter.Length() - PullStopMeters) : skill.Knockback;
                _pendingHits.Add((judgeAt + Latency,
                    new SandboxHit(target, skill.Damage, knockback, from, skill.HitStop, skill.Shake)));
            }

            onJudged(hits);
        }

        for (var i = 0; i < _pendingHits.Count;)
        {
            if (_pendingHits[i].Due <= now)
            {
                var hit = _pendingHits[i].Hit;
                _pendingHits.RemoveAt(i);
                apply(hit);
            }
            else
            {
                i++;
            }
        }
    }

    private static Int32 Nearest(Vector3 from, IReadOnlyList<Vector3> targets, List<Int32> takenTargets, float within,
        Func<Int32, bool> allowed)
    {
        var best = -1;
        var bestDistance = within;
        for (var i = 0; i < targets.Count; i++)
        {
            var between = targets[i] - from;
            between.Y = 0;
            var distance = between.Length();
            if (distance <= bestDistance && !takenTargets.Contains(i) && allowed(i))
            {
                best = i;
                bestDistance = distance;
            }
        }

        return best;
    }
}
