namespace GameClient.Game;

/// <summary>
/// 내 공격의 클라이언트 예측. 보내는 순간 동작을 틀고(예측), 서버 결과가 오면 동작을 다시 틀지 않으며(확정),
/// 거절되면 동작을 끊는다(되돌림). 판정은 여전히 서버만 한다 -- 예측하는 것은 내 동작뿐이다.
/// </summary>
public sealed class AttackPrediction
{
    // 이 안에 결과가 없으면 허공을 벤 것으로 본다(범위 기술이 아무도 못 맞히면 서버는 알리지 않는다).
    public const double ResultWindow = 1.5;
    private const Int32 MsPerSecond = 1000;

    private readonly Dictionary<Byte, (double SentAt, bool Confirmed)> _pendingAttacks = [];
    private double _leadSum;

    public Int32 Predicted { get; private set; }
    public Int32 Confirmed { get; private set; }
    public Int32 RolledBack { get; private set; }

    /// <summary>예측 동작이 서버 결과보다 먼저 시작한 평균 시간(ms) = 보냄부터 첫 결과까지.</summary>
    public double AverageLeadMs => Confirmed > 0 ? _leadSum / Confirmed * MsPerSecond : 0;

    public void OnSent(Byte skill, double now)
    {
        _pendingAttacks[skill] = (now, false);
        Predicted++;
    }

    /// <summary>내 공격 결과. 참이면 이미 예측으로 튼 동작이라 다시 틀지 않는다(범위 기술은 대상마다 결과가 오므로 창 안이면 모두 참).</summary>
    public bool TryConfirm(Byte skill, double now)
    {
        if (!_pendingAttacks.TryGetValue(skill, out var entry))
        {
            return false;
        }

        if (now - entry.SentAt > ResultWindow)
        {
            _pendingAttacks.Remove(skill);
            return false;
        }

        if (!entry.Confirmed)
        {
            _pendingAttacks[skill] = (entry.SentAt, true);
            Confirmed++;
            _leadSum += now - entry.SentAt;
        }

        return true;
    }

    /// <summary>참이면 예측으로 튼 동작을 끊어야 한다(아직 결과가 하나도 오지 않은 공격의 거절).</summary>
    public bool TryRollBack(Byte skill)
    {
        if (!_pendingAttacks.TryGetValue(skill, out var entry) || entry.Confirmed)
        {
            return false;
        }

        _pendingAttacks.Remove(skill);
        RolledBack++;
        return true;
    }

    public string Describe() =>
        $"predicted={Predicted} confirmed={Confirmed} rolledBack={RolledBack} predictLeadMs={AverageLeadMs:F0}";
}
