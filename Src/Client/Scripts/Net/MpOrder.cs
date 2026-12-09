namespace GameClient.Net;

/// <summary>
/// Z2CMpNotify 는 기술·물약(요청 처리 스레드 큐)과 자연 회복(틱)에서 따로 나가 늦게 닿을 수 있다. MP 가 가득 차면 회복 통지가 더 없어
/// 늦게 닿은 옛 값이 그대로 남으므로, 서버가 실은 순번(seq)으로 옛 값을 버린다. 순번은 존마다 0 부터라 입장 통지에서 <see cref="Reset"/>.
/// </summary>
public sealed class MpOrder
{
    private bool known_;
    private uint last_;

    /// <summary>입장 통지(Z2CEnterZoneNotify)를 받았을 때. 새 존은 순번을 0 부터 센다.</summary>
    public void Reset() => known_ = false;

    /// <summary>이번 존에서 받은 가장 큰 순번 이상이면 true(같은 순번은 같은 값이다). 넘침은 차이로 비교한다.</summary>
    public bool Accept(uint seq)
    {
        if (known_ && unchecked((int)(seq - last_)) < 0)
        {
            return false;
        }

        known_ = true;
        last_ = seq;
        return true;
    }
}
