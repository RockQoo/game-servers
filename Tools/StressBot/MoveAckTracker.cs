namespace StressBot;

public enum MoveAckDrop
{
    Merged,    // 뒤 이동의 확인이 먼저 옴: 서버가 한 틱에 겹친 이동을 하나로 확정했다(지연이 아니다)
    Cleared,   // 존 이동·서버 보정·봇 끝으로 비움
    Expired,   // expireTicks 넘게 확인 없음
}

/// <summary>
/// 이동 확인 지연(moveAckMs)의 짝 맞추기: 보낸 좌표와 같은 좌표의 자기 이동 통지로 짝짓는다. 시각은 Stopwatch 틱.
/// 개수 상한을 두지 않는다: 두면 그 개수 x 보내는 주기보다 늦은 확인이 버려져 큰 지연만 빠진다.
/// 짝 없이 빠지는 이동은 모두 onDropped 로 알린다(만료는 다음 Track 때만 보므로, 남은 것은 끝에 Clear 로 알려야 한다).
/// </summary>
public sealed class MoveAckTracker(long expireTicks, Action<long, MoveAckDrop>? onDropped = null)
{
    private readonly Queue<(float X, float Y, long SentAt)> inFlight_ = [];

    public int Count => inFlight_.Count;

    public void Track(float x, float y, long sentAt)
    {
        while (inFlight_.TryPeek(out var oldest) && sentAt - oldest.SentAt > expireTicks)
        {
            inFlight_.Dequeue();
            onDropped?.Invoke(oldest.SentAt, MoveAckDrop.Expired);
        }

        inFlight_.Enqueue((x, y, sentAt));
    }

    /// <summary>짝이 있으면 그 이동의 보낸 시각. 서 있을 때 다시 알린 좌표·입장 직후 좌표 등 재지 않은 이동이면 false.</summary>
    public bool TryMatch(float x, float y, out long sentAt)
    {
        var index = 0;
        foreach (var move in inFlight_)
        {
            if (move.X == x && move.Y == y)
            {
                for (var i = 0; i < index; ++i)
                {
                    onDropped?.Invoke(inFlight_.Dequeue().SentAt, MoveAckDrop.Merged);
                }

                sentAt = inFlight_.Dequeue().SentAt;
                return true;
            }

            ++index;
        }

        sentAt = 0;
        return false;
    }

    public void Clear()
    {
        while (inFlight_.TryDequeue(out var move))
        {
            onDropped?.Invoke(move.SentAt, MoveAckDrop.Cleared);
        }
    }
}
