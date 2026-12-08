namespace GameClient.Net;

/// <summary>
/// 서버가 거절한 내 이동(Z2CMoveCorrect)을 받는다: 내 좌표를 서버 좌표로 바로 바꾸고(보간 없음) 이유별로 센다. 클라이언트·봇 공용.
/// 다음 이동은 서버가 이 좌표에서 재므로, 받은 뒤 보정 좌표에서 다시 걸으면 연속 거절이 나지 않는다(서버 MoveRequestTest).
/// </summary>
public sealed class MoveCorrection
{
    private readonly SortedDictionary<MoveReject, int> counts_ = [];

    public int Total { get; private set; }

    public IReadOnlyDictionary<MoveReject, int> Counts => counts_;

    /// <returns>옮길 좌표와 이유. 못 읽었거나 좌표가 유한하지 않으면 null(그대로 둔다).</returns>
    public (float X, float Y, MoveReject Reason)? OnCorrect(ReadOnlySpan<byte> body)
    {
        if (!Packets.Z2CMoveCorrect.TryRead(body, out var correct)
            || !float.IsFinite(correct.Position.X) || !float.IsFinite(correct.Position.Y))
        {
            return null;
        }

        counts_[correct.Reason] = counts_.GetValueOrDefault(correct.Reason) + 1;
        Total++;
        return (correct.Position.X, correct.Position.Y, correct.Reason);
    }

    /// <summary>요약 줄용("TooFast:2,TooFar:1", 없으면 빈 문자열).</summary>
    public string Describe() => string.Join(",", counts_.Select(pair => $"{pair.Key}:{pair.Value}"));
}
