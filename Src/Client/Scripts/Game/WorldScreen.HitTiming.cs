using Godot;

namespace GameClient.Game;

/// <summary>
/// 맞은 쪽 반응(맞는 동작·피해 숫자·불꽃·번쩍임·히트스톱·HP 막대·쓰러짐)을 때린 쪽 동작의 칼·손이 닿는 순간에 튼다.
/// 판정은 서버가 이미 끝냈다: HP 값은 받는 즉시 저장하고 화면만 늦춘다.
/// </summary>
public partial class WorldScreen
{
    // 닿는 시각을 잘못 적어도 결과가 너무 늦게 보이지 않게
    private const double MaxHitDelaySeconds = 0.7;

    private readonly record struct HitReaction(
        Int64 Attacker, Int64 Target, Int32 Damage, bool IsFelt, bool IsKilled, bool IsOwnHp);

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
                isOnMe: isOnMe, isKilled: hit.IsKilled);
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
