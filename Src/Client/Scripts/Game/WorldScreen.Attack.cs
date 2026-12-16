using GameClient.Net;
using Godot;

namespace GameClient.Game;

// 기본 공격(좌클릭 연타)·퀵슬롯 기술·자동 공격(--tour·--fight). 모든 기술은 캐릭터가 보는 방향으로 나간다(C2ZAttack aimDir, 대상 0).
public partial class WorldScreen
{
    // 자동 공격이 대상을 보는 방향을 셀 수 없을 만큼 가까우면 보던 방향 그대로
    private const float MinAimLengthSquared = 0.0001f;

    // 직업 기술 전부: 앞 BasicSkills.Count 개가 기본 공격 단계, 그 뒤가 퀵슬롯 기술(기술 창 순서). _skillReadyTimes 가 같은 번호를 쓴다.
    private readonly IReadOnlyList<SkillSpec> _mySkills;
    private readonly BasicCombo _combo = new();
    private double _basicPressedAt = LongAgoSeconds;

    private Int32 SkillIndexOf(Byte skillId)
    {
        for (var index = 0; index < _mySkills.Count; index++)
        {
            if (_mySkills[index].Id == skillId)
            {
                return index;
            }
        }

        return -1;
    }

    private void PressBasicAttack()
    {
        _basicPressedAt = Now;
        TryBasicAttack(aim: null);
    }

    // 앞 동작 중에 누른 것은 BufferWindow 동안 기억했다가 끊을 수 있게 되면 쓴다(샌드박스와 같은 손맛).
    private void UpdateBasicAttackBuffer()
    {
        if (Now - _basicPressedAt <= BasicCombo.BufferWindow)
        {
            TryBasicAttack(aim: null);
        }
    }

    private bool TryBasicAttack(Vector2? aim)
    {
        if (_combo.IsRecovering(Now) || _cast.IsCasting(Now))
        {
            return false;
        }

        var step = _combo.NextStep(Now, _myClass.BasicSkills.Count);
        if (Now < _skillReadyTimes[step] || !TrySendSkill(step, aim, isManual: false))
        {
            return false;
        }

        _combo.OnSent(step, _mySkills[step], Now);
        _basicPressedAt = LongAgoSeconds;
        return true;
    }

    private void UseQuickSkill(Byte skillId)
    {
        var index = SkillIndexOf(skillId);
        if (index < 0)
        {
            return;
        }

        if (_mySkills[index].Effect != SkillEffect.None)
        {
            _combo.Reset();
            TryUseSelfSkill(index, isManual: true);
            return;
        }

        TrySendSkill(index, aim: null, isManual: true);
    }

    /// <summary>
    /// 판정은 서버가 한다: 여기서 거르는 것은 보내 봐야 거절될 것(시전 중·쿨다운·MP)뿐이다. 대상 없이 보내도 서버가 보는 방향으로 쓴다.
    /// <paramref name="aim"/>이 없으면 캐릭터가 보는 방향.
    /// </summary>
    private bool TrySendSkill(Int32 index, Vector2? aim, bool isManual)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return false;
        }

        var skill = _mySkills[index];
        if (!IsSkillReady(index, skill, isManual) || !HasMpFor(skill, isManual))
        {
            return false;
        }

        var direction = aim ?? FacingAim();
        link.Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id, new Packets.Direction(direction.X, direction.Y)));
        _hud.IncrementSent();
        _mySkillSentAt = Now;
        PredictMySwing(skill, direction);
        _skillReadyTimes[index] = AttackCooldown.OnSent(Now, skill.Cooldown);
        // 시전 통지가 오기 전에도 다른 기술을 보내지 않게 미리 막는다(통지가 오면 그 값으로 맞추고, 거절되면 푼다).
        _cast.OnSent(skill, Now);
        if (index >= _myClass.BasicSkills.Count)
        {
            _combo.OnOtherSkill(skill, Now);
        }

        _attacksSent++;
        return true;
    }

    private bool IsSkillReady(Int32 index, SkillSpec skill, bool isManual)
    {
        var reason = _cast.IsCasting(Now) ? $"시전 중입니다 ({_cast.Until - Now:F1}초)."
            : Now < _skillReadyTimes[index] ? $"{skill.Name} 재사용 대기 중 ({_skillReadyTimes[index] - Now:F1}초)"
            : null;
        if (reason is not null && isManual)
        {
            _hud.AddSystemLine(reason);
        }

        return reason is null;
    }

    private Vector2 FacingAim()
    {
        var (x, y) = _mine?.FacingDirection ?? (1f, 0f);
        return new Vector2(x, y);
    }

    // 시전 기술은 서버의 시전 시작 통지가 동작을 정하므로 예측하지 않는다. 점멸(self)은 Move 통지가 그린다.
    private void PredictMySwing(SkillSpec skill, Vector2 direction)
    {
        if (skill.CastMs > 0 || skill.IsSelf || _mine is null)
        {
            return;
        }

        _mine.FaceTowards(_mine.Position + new Vector3(direction.X, 0, -direction.Y));
        _mine.PlayAttack(skill.Clip, skill.FirstHitMs);
        ShowMyRay(skill, direction);
        _prediction.OnSent(skill.Id, Now);
        MarkSwing(_myId, skill.Id, skill);
    }
}
