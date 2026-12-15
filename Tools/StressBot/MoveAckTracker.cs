namespace StressBot;

public enum MoveAckDrop
{
    // 뒤 이동의 확인이 먼저 옴: 서버가 한 틱에 겹친 이동을 하나로 확정했다(지연이 아니다)
    Merged,
    // 존 이동·서버 보정·봇 끝으로 비움
    Cleared,
    // expireTicks 넘게 확인 없음
    Expired,
}

/// <summary>
/// 이동 확인 지연(moveAckMs)의 짝 맞추기: 보낸 좌표와 같은 좌표의 자기 이동 통지로 짝짓는다. 시각은 Stopwatch 틱.
/// 개수 상한을 두지 않는다: 두면 그 개수 x 보내는 주기보다 늦은 확인이 버려져 큰 지연만 빠진다.
/// 짝 없이 빠지는 이동은 모두 onDropped 로 알린다(만료는 다음 Track 때만 보므로, 남은 것은 끝에 Clear 로 알려야 한다).
/// </summary>
public sealed class MoveAckTracker(Int64 expireTicks, Action<Int64, MoveAckDrop>? onDropped = null)
{
    private readonly Queue<(float X, float Y, Int64 SentAt)> _inFlight = [];

    public Int32 Count => _inFlight.Count;

    public void Track(float x, float y, Int64 sentAt)
    {
        while (_inFlight.TryPeek(out var oldest) && sentAt - oldest.SentAt > expireTicks)
        {
            _inFlight.Dequeue();
            onDropped?.Invoke(oldest.SentAt, MoveAckDrop.Expired);
        }

        _inFlight.Enqueue((x, y, sentAt));
    }

    /// <summary>짝이 있으면 그 이동의 보낸 시각. 서 있을 때 다시 알린 좌표·입장 직후 좌표 등 재지 않은 이동이면 false.</summary>
    public bool TryMatch(float x, float y, out Int64 sentAt)
    {
        var index = 0;
        foreach (var move in _inFlight)
        {
            if (move.X == x && move.Y == y)
            {
                for (var i = 0; i < index; ++i)
                {
                    onDropped?.Invoke(_inFlight.Dequeue().SentAt, MoveAckDrop.Merged);
                }

                sentAt = _inFlight.Dequeue().SentAt;
                return true;
            }

            ++index;
        }

        sentAt = 0;
        return false;
    }

    public void Clear()
    {
        while (_inFlight.TryDequeue(out var move))
        {
            onDropped?.Invoke(move.SentAt, MoveAckDrop.Cleared);
        }
    }
}
