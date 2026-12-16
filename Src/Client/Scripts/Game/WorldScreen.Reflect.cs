using GameClient.Net;

namespace GameClient.Game;

// 자기 기술(반사)과 그 자동 사용·남은 초 표시.
public partial class WorldScreen
{
    /// <summary>결과는 EffectStart 통지로 온다.</summary>
    private void TryUseSelfSkill(Int32 index, bool isManual)
    {
        if (_myHp <= 0 || _main.Link is not { IsConnected: true } link)
        {
            return;
        }

        var skill = _mySkills[index];
        if (!IsSelfSkillReady(index, skill, isManual) || !HasMpFor(skill, isManual))
        {
            return;
        }

        var (aimX, aimY) = _mine?.FacingDirection ?? (1f, 0f);
        link.Send(PacketId.C2ZAttack, Packets.Attack(0, skill.Id, new Packets.Direction(aimX, aimY)));
        _hud.IncrementSent();
        // 미리 쿨다운을 건다. 서버가 거절하면(Z2CAttackRejected) 보내기 전 값으로 되돌린다.
        _skillReadyTimes[index] = _selfSkill.OnSent(skill.Id, index, _skillReadyTimes[index], Now, skill.Cooldown);
        _attacksSent++;
    }

    // 직접 누른 것이면 왜 못 쓰는지 알린다.
    private bool IsSelfSkillReady(Int32 index, SkillSpec skill, bool isManual)
    {
        if (SelfSkillCooldown.CanSend(_cast.IsCasting(Now), Now, _skillReadyTimes[index]))
        {
            return true;
        }

        if (isManual)
        {
            _hud.AddSystemLine(_cast.IsCasting(Now)
                ? $"시전 중입니다 ({_cast.Until - Now:F1}초)."
                : $"{skill.Name} 재사용 대기 중 ({_skillReadyTimes[index] - Now:F1}초)");
        }

        return false;
    }

    private void TryAutoReflect()
    {
        var index = ReflectSkillIndex();
        if (index < 0 || Now < _reflectUntil || Now < _skillReadyTimes[index])
        {
            return;
        }

        var hasNearMonster = _others.Values.Any(other => other.Kind == UnitKind.Monster && other.Hp > 0
            && ((other.X - _x) * (other.X - _x)) + ((other.Y - _y) * (other.Y - _y)) <= ReflectNear * ReflectNear);
        if (hasNearMonster)
        {
            TryUseSelfSkill(index, isManual: false);
        }
    }

    // 퀵슬롯에 올렸는지와 상관없이 직업 기술에서 찾는다(--reflect·--shop-demo). 없으면 -1.
    private Int32 ReflectSkillIndex()
    {
        for (var index = 0; index < _mySkills.Count; index++)
        {
            if (_mySkills[index].Effect == SkillEffect.ReflectKill)
            {
                return index;
            }
        }

        return -1;
    }

    private string ReflectTag() => ReflectSecondsLeft() is > 0 and var left ? $"  [반사 {left}]" : string.Empty;

    private Int32 ReflectSecondsLeft() => (Int32)Math.Ceiling(Math.Max(0, _reflectUntil - Now));

    // 남은 초가 바뀔 때만 다시 쓴다: 프레임마다 글자를 바꾸지 않게.
    private void RefreshReflectLabel()
    {
        var left = ReflectSecondsLeft();
        if (left != _reflectShownSeconds && _mine is not null)
        {
            _reflectShownSeconds = left;
            _mine.DisplayName = MyLabel();
        }
    }
}
