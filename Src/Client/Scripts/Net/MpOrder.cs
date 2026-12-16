namespace GameClient.Net;

/// <summary>
/// Z2CMpNotify 는 기술·물약(요청 처리 스레드 큐)과 자연 회복(틱)에서 따로 나가 늦게 닿을 수 있다. MP 가 가득 차면 회복 통지가 더 없어
/// 늦게 닿은 옛 값이 그대로 남으므로, 서버가 실은 순번(seq)으로 옛 값을 버린다. 순번은 존마다 0 부터라 입장 통지에서 <see cref="Reset"/>.
/// 옛 존 통지는 다른 서버 연결로 와 새 존 입장보다 늦게 닿을 수 있다: 순번이 크면 새 존 통지를 오래 막으므로 존 번호로 먼저 버린다.
/// </summary>
public sealed class MpOrder
{
    private UInt32 _zoneId;
    private bool _hasLast;
    private UInt32 _last;

    /// <summary>입장 통지(Z2CEnterZoneNotify)를 받았을 때. 새 존은 순번을 0 부터 센다.</summary>
    public void Reset(UInt32 zoneId)
    {
        _zoneId = zoneId;
        _hasLast = false;
    }

    /// <summary>마지막 입장 존의 통지이고 그 존에서 받은 가장 큰 순번 이상이면 true(같은 순번은 같은 값이다). 넘침은 차이로 비교한다.</summary>
    public bool TryAccept(UInt32 zoneId, UInt32 seq)
    {
        if (zoneId != _zoneId)
        {
            return false;
        }

        if (_hasLast && unchecked((Int32)(seq - _last)) < 0)
        {
            return false;
        }

        _hasLast = true;
        _last = seq;
        return true;
    }
}
