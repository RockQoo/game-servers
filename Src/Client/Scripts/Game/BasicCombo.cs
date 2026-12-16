using GameClient.Net;

namespace GameClient.Game;

/// <summary>
/// 기본 공격(좌클릭) 연타 단계. 앞 동작이 끊을 수 있게 된 뒤 <see cref="ChainGrace"/> 안에 다시 누르면 다음 단계,
/// 늦으면 첫 단계로 돌아간다(전투 샌드박스와 같은 손맛). 서버는 단계 순서를 보지 않고 단계마다 쿨다운만 본다.
/// </summary>
public sealed class BasicCombo
{
    /// <summary>초. 샌드박스 SandboxSkill.ChainGrace 와 같다.</summary>
    public const double ChainGrace = 0.45;

    /// <summary>초. 동작 중에 누른 것은 이만큼 기억했다가 끊을 수 있게 되면 쓴다(샌드박스 BufferWindow).</summary>
    public const double BufferWindow = 0.35;

    // 마지막 타격 뒤 이만큼 지나면 끊을 수 있다(샌드박스 RecoverAfterLastHit)
    private const double RecoverAfterLastHit = 0.12;

    // 마지막으로 보낸 단계(-1 = 없음)
    private Int32 _step = -1;
    private double _cancelableAt;

    /// <summary>앞 단계 동작이 아직 끊을 수 없다.</summary>
    public bool IsRecovering(double now) => now < _cancelableAt;

    public Int32 NextStep(double now, Int32 stepCount) =>
        _step >= 0 && now <= _cancelableAt + ChainGrace ? (_step + 1) % stepCount : 0;

    public void OnSent(Int32 step, SkillSpec skill, double now)
    {
        _step = step;
        _cancelableAt = now + (skill.LastHitMs / SkillSpec.MsPerSecond) + RecoverAfterLastHit;
    }

    /// <summary>
    /// 다른 기술을 쓰면 연타가 끊기고, 그 동작을 끊을 수 있을 때까지 기본 공격도 기다린다.
    /// 서버는 범위 기술의 마지막 타격까지 Casting 으로 거절하고 클라이언트 잠금은 보낸 시각부터 세므로 여유가 있어야 한다.
    /// </summary>
    public void OnOtherSkill(SkillSpec skill, double now)
    {
        _step = -1;
        _cancelableAt = Math.Max(_cancelableAt,
            now + ((skill.CastMs + skill.LastHitMs) / SkillSpec.MsPerSecond) + RecoverAfterLastHit);
    }

    /// <summary>회피하면 연타가 끊긴다.</summary>
    public void Reset() => _step = -1;
}
