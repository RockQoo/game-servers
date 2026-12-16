using GameClient.Game.Fx;
using GameClient.Net;
using Godot;

namespace GameClient.Game;

/// <summary>
/// 기술 연출을 서버 통지 시각에 맞춘다(skills.csv fx). 범위 마법은 Swing(시전 기술은 CastStart) + 첫 타격 시각에 터지고,
/// 직선 투사체는 Launch 마다, 연쇄 번개는 맞은 통지마다 줄기 하나, 레이는 쏘는 순간 빠른 화살이다.
/// </summary>
public partial class WorldScreen
{
    // 레이가 대상 몸에 닿는 너비(서버 단위, 대상 반지름 몫)
    private const float RayTargetRadius = 2f;

    private SkillFx _skillFx = null!;
    // 내가 마지막으로 기술을 보낸 시각(돌진 그리기를 내 동작 시작에 맞춘다)
    private double _mySkillSentAt;

    private Vector3 NotifyPoint(Packets.Position at) => ToWorld(at.X, at.Y);

    private void ShowCastFx(Packets.Z2CSkillNotify notify, SkillSpec spec) =>
        _skillFx.CastStart(notify.Caster, spec, NotifyPoint(notify.CasterAt), NotifyPoint(notify.AimAt),
            (spec.CastMs + spec.FirstHitMs) / SkillSpec.MsPerSecond);

    private void ShowSwingFx(Packets.Z2CSkillNotify notify, SkillSpec spec)
    {
        // 시전 기술(운석)은 시전 시작에서 이미 맡았다
        if (spec.CastMs == 0)
        {
            _skillFx.Swing(notify.Caster, spec, NotifyPoint(notify.CasterAt), NotifyPoint(notify.AimAt),
                notify.DurationMs / SkillSpec.MsPerSecond);
        }
    }

    // 투사체는 쏘는 순간 동작을 튼다(맞았다는 통지는 닿은 뒤에 온다). 내 것은 보낼 때 이미 틀었다.
    private void OnLaunch(Packets.Z2CSkillNotify notify, SkillSpec? spec, bool isMine)
    {
        if (!isMine && !IsSwingPlaying(notify.Caster, notify.Skill))
        {
            ViewOf(notify.Caster)?.PlayAttack(spec?.Clip ?? string.Empty, spec?.FirstHitMs ?? 0);
        }

        var seconds = notify.DurationMs / SkillSpec.MsPerSecond;
        var to = NotifyPoint(notify.AimAt);
        // 직선 투사체는 서버가 쏜 자리(casterAt)에서 멈추는 자리(aimAt)로 곧게 난다.
        if (spec is { IsStraightProjectile: true } straight
            && _skillFx.TryLaunch(straight, NotifyPoint(notify.CasterAt), to, seconds))
        {
            return;
        }

        var from = ViewOf(notify.Caster)?.Position ?? NotifyPoint(notify.CasterAt);
        var target = notify.Target;
        Func<Vector3?> follow = spec is { IsStraightProjectile: true } ? () => null : () => ViewOf(target)?.Position;
        _skillEffects.ShowProjectile(from, to, follow, seconds);
    }

    // 결과 통지로 그리는 연출: 연쇄 번개 줄기, 남의 레이(내 레이는 쏠 때 그렸다).
    private void ShowHitFx(Int64 attacker, CharacterView? attackerView, CharacterView? targetView, SkillSpec? spec)
    {
        if (spec is not { } known || attackerView is null || targetView is null)
        {
            return;
        }

        if (known.Fx == "chain_lightning")
        {
            var (x, y) = attackerView.FacingDirection;
            var hand = SpellLooks.Hand(attackerView.Position, new Vector3(x, 0, -y));
            _skillFx.ChainHit(attacker, known, hand, targetView.Position);
        }
        else if (IsRay(known) && attacker != _myId)
        {
            _skillFx.Ray(known, attackerView.Position, targetView.Position);
        }
    }

    private static bool IsRay(SkillSpec spec) => spec is { Shape: SkillShape.Line, IsProjectile: false, MaxTargets: 1 }
        && ProjectileLook.Find(spec.Fx) is not null;

    // 내 레이: 결과를 기다리지 않고 쏘는 순간 보는 방향으로. 직선 위 가장 가까운 유닛에서 멈춘다(맞았는지는 서버 결과가 말한다).
    private void ShowMyRay(SkillSpec skill, Vector2 direction)
    {
        if (!IsRay(skill) || _mine is null)
        {
            return;
        }

        var reach = skill.Size;
        foreach (var other in _others.Values)
        {
            var (dx, dy) = (other.X - _x, other.Y - _y);
            var along = (dx * direction.X) + (dy * direction.Y);
            var side = MathF.Abs((dx * direction.Y) - (dy * direction.X));
            if (other.Kind != UnitKind.Loot && along > 0 && along < reach
                && side <= (skill.Width / 2) + RayTargetRadius)
            {
                reach = along;
            }
        }

        _skillFx.Ray(skill, _mine.Position, ToWorld(_x + (direction.X * reach), _y + (direction.Y * reach)));
    }

    // 돌진·점멸: 서버는 요청 순간 옮겼다. 결과(판정)와 상관없이 이 자리를 받아들이고, 화면은 동작의 move_from_ms~move_to_ms 에 옮긴다.
    // 내 것은 동작을 보낼 때 이미 틀었으니 그만큼 덜 기다린다. 미끄러지는 동안 걷기를 막는다(걸음이 목표를 바꾸면 돌진이 꺾여 보인다).
    private void OnCasterMove(Packets.Z2CSkillNotify notify, SkillSpec? spec, bool isMine)
    {
        var fromMs = spec?.MoveFromMs ?? 0;
        var seconds = Math.Max(0, notify.DurationMs - fromMs) / (float)SkillSpec.MsPerSecond;
        var delay = (fromMs / SkillSpec.MsPerSecond) - (isMine ? Now - _mySkillSentAt : 0);
        if (isMine)
        {
            AdoptForcedPosition(notify.AimAt.X, notify.AimAt.Y);
            _dodgeLockUntil = Math.Max(_dodgeLockUntil, Now + Math.Max(0, delay) + seconds);
            _casterMovedMe++;
        }

        var (from, to) = (NotifyPoint(notify.CasterAt), NotifyPoint(notify.AimAt));
        var isBlink = spec is { CasterMove: SkillMove.Blink };
        Action? onStart = isBlink && spec is { } blink ? () => _skillFx.Blink(blink, from, to) : null;
        ViewOf(notify.Caster)?.DashTo(to, delay, seconds, isBlink, onStart);
    }
}
