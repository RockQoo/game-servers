using GameClient.Net;
using Godot;

namespace GameClient.Game;

// 자동 공격(--tour·--fight·F2): 가장 가까운 대상 쪽으로 돌아서서 퀵슬롯 기술(칸 순서)을 먼저, 없으면 기본 공격 연타를 쓴다.
public partial class WorldScreen
{
    // --fight: 기본 공격이 닿는 거리의 이 비율까지 다가가 선다(가장자리에 서면 대상이 조금만 움직여도 빗나간다)
    private const float FightStandReachRatio = 0.7f;

    // 대상까지 다가가는 중(사거리 밖에서 시작해 FightStandReachRatio 안에 들면 멈춘다)
    private bool _isFightApproaching;

    private readonly record struct Foe(Int64 Id, float X, float Y, float Distance, float Slack);

    // 다른 존 대상은 서버가 사거리에 여유를 더하므로 여기서도 더한다(Docs/zone-boundary-combat.html).
    private Foe? NearestFoe()
    {
        Foe? nearest = null;
        foreach (var (id, other) in _others)
        {
            if (other.Hp <= 0 || !(other.Kind == UnitKind.Monster || (_isPvpOn && other.Kind == UnitKind.Player)))
            {
                continue;
            }

            var distance = new Vector2(other.X - _x, other.Y - _y).Length();
            if (nearest is null || distance < nearest.Value.Distance)
            {
                var slack = ZoneLayout.ZoneIdOf(other.X, other.Y) == _zoneId ? 0f : Skills.GhostRangeSlack;
                nearest = new Foe(id, other.X, other.Y, distance, slack);
            }
        }

        return nearest;
    }

    private void AutoAttack()
    {
        if (_cast.IsCasting(Now) || _combo.IsRecovering(Now) || NearestFoe() is not { } foe)
        {
            return;
        }

        var toFoe = new Vector2(foe.X - _x, foe.Y - _y);
        Vector2? aim = toFoe.LengthSquared() > MinAimLengthSquared ? toFoe.Normalized() : null;
        // 걷는 중엔 시전 없는 기술만: 걸으면 서버가 시전을 취소한다. 막 멈춘 직후도 걷는 것으로 본다(마지막 이동이 다음 서버 틱에 들어간다).
        var isWalking = _isTouring || (_main.Options.Goto is not null && !_hasReachedGoto)
            || Now - _steppedAt < StandStillBeforeCast;
        _mine?.FaceTowards(ToWorld(foe.X, foe.Y));
        for (var slot = 0; slot < QuickSlotLayout.Count; slot++)
        {
            if (_quickSlots[slot] is { Kind: QuickSlotKind.Skill } quick
                && SkillIndexOf((Byte)quick.Id) is var index and >= 0
                && IsAutoUsable(_mySkills[index], foe, isWalking) && Now >= _skillReadyTimes[index]
                && TrySendSkill(index, aim, isManual: false))
            {
                return;
            }
        }

        if (foe.Distance <= _myClass.BasicAttack.Reach + foe.Slack)
        {
            TryBasicAttack(aim);
        }
    }

    // 자기 효과(반사)는 --reflect 가 따로 켠다. 점멸은 대상이 기본 공격 밖일 때 다가가는 데 쓴다.
    // 대상 0 으로 보내므로 원+target 은 대상이 원 중심 거리(range) 둘레에 있을 때만 쓴다(붙은 대상에 쓰면 빗나간다).
    private bool IsAutoUsable(SkillSpec skill, Foe foe, bool isWalking)
    {
        if (skill.Effect != SkillEffect.None || (isWalking && skill.CastMs > 0))
        {
            return false;
        }

        return skill.CasterMove == SkillMove.Blink
            ? foe.Distance > _myClass.BasicAttack.Reach + foe.Slack
            : skill.CanReachAimedAt(foe.Distance, foe.Slack);
    }

    // --fight: 기본 공격이 닿지 않으면 가장 가까운 대상 쪽으로 걸어간다(훈련장 허수아비 사각형 가운데에 서도 싸우게).
    private Vector2? FightApproachDirection()
    {
        if (!_main.Options.IsFightEnabled || NearestFoe() is not { } foe)
        {
            return null;
        }

        var reach = _myClass.BasicAttack.Reach + foe.Slack;
        _isFightApproaching = foe.Distance > reach
            || (_isFightApproaching && foe.Distance > _myClass.BasicAttack.Reach * FightStandReachRatio);
        return _isFightApproaching ? new Vector2(foe.X - _x, foe.Y - _y) : null;
    }
}
