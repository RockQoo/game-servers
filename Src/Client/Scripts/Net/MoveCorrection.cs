namespace GameClient.Net;

/// <summary>
/// 서버가 거절한 내 이동(Z2CMoveCorrect)을 받는다: 내 좌표를 서버가 받아들인 마지막 요청 좌표로 바로 바꾸고(보간 없음) 이유별로 센다. 클라이언트·봇 공용.
/// 받자마자 그 좌표를 한 번 보낸다: 서버는 보정 좌표 가까이에서 온 이동이 와야 보정 기다림을 끝내는데, 다음 걸음은 프레임·송신 간격에 따라
/// 그 가까이(0.1초치) 밖일 수 있다(서버 MoveRequestTest.CorrectionEchoEndsTheWait).
/// </summary>
public sealed class MoveCorrection
{
    /// <summary>
    /// 한 프레임에 움직일 시간의 상한(초). 프레임이 멈췄다 돌아와도(창 끌기·디버거) 그 시간만큼 한 번에 뛰지 않게 한다:
    /// 서버 이동 예산은 1초치(zone.cfg move.budget_max_sec)에서 멈춰 그보다 긴 한 걸음은 TooFast 로 보정된다. 0.1초 = 서버 틱 두 번.
    /// </summary>
    public const float MaxStepSeconds = 0.1f;

    public static float ClampStepSeconds(float dt) => Math.Clamp(dt, 0f, MaxStepSeconds);

    private readonly SortedDictionary<MoveReject, int> counts_ = [];

    public int Total { get; private set; }

    public IReadOnlyDictionary<MoveReject, int> Counts => counts_;

    /// <param name="send">보정 좌표 그대로의 C2ZMove 를 바로 보낸다. 부르는 쪽은 이 송신 기준으로 송신 간격을 다시 맞춘다.</param>
    /// <returns>옮길 좌표와 이유. 못 읽었거나 좌표가 유한하지 않으면 null(그대로 두고 보내지 않는다).</returns>
    public (float X, float Y, MoveReject Reason)? OnCorrect(ReadOnlySpan<byte> body, Action<PacketId, byte[]> send)
    {
        if (!Packets.Z2CMoveCorrect.TryRead(body, out var correct)
            || !float.IsFinite(correct.Position.X) || !float.IsFinite(correct.Position.Y))
        {
            return null;
        }

        counts_[correct.Reason] = counts_.GetValueOrDefault(correct.Reason) + 1;
        Total++;
        send(PacketId.C2ZMove, Packets.Move(correct.Position.X, correct.Position.Y));
        return (correct.Position.X, correct.Position.Y, correct.Reason);
    }

    /// <summary>요약 줄용("TooFast:2,TooFar:1", 없으면 빈 문자열).</summary>
    public string Describe() => string.Join(",", counts_.Select(pair => $"{pair.Key}:{pair.Value}"));
}
