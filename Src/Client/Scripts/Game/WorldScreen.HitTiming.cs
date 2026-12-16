using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 맞은 쪽 반응(맞는 동작·피해 숫자·불꽃·번쩍임·히트스톱·HP 막대·쓰러짐)을 때린 쪽 동작의 칼·손이 닿는 순간에 튼다.
/// 판정은 서버가 이미 끝냈다: HP 값은 받는 즉시 저장하고 화면만 늦춘다.
/// 서버는 타격 시각(skills.csv hit_times_ms)에 결과를 보내고 첫 타격이 늦으면 먼저 Swing 을 보낸다. 그때 튼 동작은 결과가 와도 다시 틀지 않아
/// 남은 시간이 거의 0 이 된다(두 번 늦추지 않는다). 결과로 처음 트는 동작(첫 타격 0 -- 몬스터 공격 등)만 클립 어림만큼 늦춘다.
/// </summary>
public partial class WorldScreen
{
    // 닿는 시각을 잘못 적어도 결과가 너무 늦게 보이지 않게
    private const double MaxHitDelaySeconds = 0.7;

    // Swing 으로 튼 동작이 이만큼 지나도록 결과가 없으면 끝난 것으로 본다(마지막 타격 뒤 여유)
    private const double SwingResultSlack = 1.0;

    // 유닛마다 Swing 으로 튼 마지막 동작(기술, 끝으로 볼 시각)
    private readonly Dictionary<Int64, (Byte Skill, double Until)> _swings = [];

    private readonly record struct HitReaction(
        Int64 Attacker, Int64 Target, Int32 Damage, bool IsFelt, bool IsKilled, bool IsOwnHp, SkillSpec? Spec);

    private void AfterHit(double seconds, Action action)
    {
        if (seconds <= 0.0)
        {
            action();
            return;
        }

        // 히트스톱(Engine.TimeScale)에 늘어나지 않게 실제 시간으로 잰다.
        var timer = GetTree().CreateTimer(Math.Min(seconds, MaxHitDelaySeconds), processAlways: true,
            processInPhysics: false, ignoreTimeScale: true);
        timer.Timeout += () =>
        {
            if (IsInsideTree())
            {
                action();
            }
        };
    }

    private void StartSwing(Int64 caster, Byte skill, SkillSpec? spec)
    {
        ViewOf(caster)?.PlayAttack(spec?.Clip ?? string.Empty, spec?.FirstHitMs ?? 0);
        MarkSwing(caster, skill, spec);
    }

    // 예측으로 튼 내 동작도 기록한다: 예측 확정 창(AttackPrediction.ResultWindow)보다 늦은 타격 결과가 동작을 다시 틀지 않게.
    private void MarkSwing(Int64 caster, Byte skill, SkillSpec? spec)
    {
        _swings[caster] = (skill, Now + ((spec?.LastHitMs ?? 0) / SkillSpec.MsPerSecond) + SwingResultSlack);
    }

    private bool IsSwingPlaying(Int64 attacker, Byte skill)
    {
        if (!_swings.TryGetValue(attacker, out var swing))
        {
            return false;
        }

        if (Now > swing.Until)
        {
            _swings.Remove(attacker);
            return false;
        }

        return swing.Skill == skill;
    }

    // 늦춘 사이에 사라진 유닛은 건너뛴다. HP 는 저장된 지금 값으로 그린다(그 사이 온 통지가 더 새롭다).
    private void ReactToHit(HitReaction hit)
    {
        if (ViewOf(hit.Target) is not { } targetView)
        {
            return;
        }

        var isOnMe = hit.Target == _myId;
        targetView.PlayHit(hit.Damage, isMine: isOnMe);
        if (hit.IsFelt)
        {
            _hitFeel.OnHit(targetView.Position, ViewOf(hit.Attacker)?.Position, isByMe: hit.Attacker == _myId,
                isOnMe: isOnMe, isKilled: hit.IsKilled, HitFeel.Strength.Of(hit.Spec));
        }

        if (isOnMe)
        {
            if (hit.IsOwnHp)
            {
                _mine?.SetHp(_myHp, _myMaxHp);
            }
        }
        else if (_others.TryGetValue(hit.Target, out var other))
        {
            other.RefreshNameplate();
        }
    }
}
