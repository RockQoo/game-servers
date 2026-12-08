using GameClient.Net;

namespace ClientTests;

// 서버가 거절한 내 이동을 받으면 그 좌표로 바로 옮기고(보간 없음) 이유별로 센다. 클라이언트(WorldScreen)·봇(Bot)이 같은 코드를 쓴다.
[TestClass]
public sealed class MoveCorrectionTests
{
    private static byte[] Correct(float x, float y, MoveReject reason) =>
        new Packets.Z2CMoveCorrect(new Packets.Position(x, y), reason).ToBytes();

    private static void Ignore(PacketId id, byte[] body)
    {
    }

    [TestMethod]
    public void CorrectionGivesTheServerPositionAndCountsByReason()
    {
        var corrections = new MoveCorrection();

        Assert.AreEqual((120f, 50f, MoveReject.TooFast), corrections.OnCorrect(Correct(120f, 50f, MoveReject.TooFast), Ignore));
        Assert.AreEqual((121f, 50f, MoveReject.TooFast), corrections.OnCorrect(Correct(121f, 50f, MoveReject.TooFast), Ignore));
        Assert.AreEqual((10f, 20f, MoveReject.NotFinite), corrections.OnCorrect(Correct(10f, 20f, MoveReject.NotFinite), Ignore));

        Assert.AreEqual(3, corrections.Total);
        Assert.AreEqual(2, corrections.Counts[MoveReject.TooFast]);
        Assert.AreEqual("NotFinite:1,TooFast:2", corrections.Describe());
    }

    // 보정을 받으면 그 좌표를 바로 한 번 보낸다(거리 0): 서버의 보정 기다림이 프레임 길이와 상관없이 RTT 뒤 이 이동으로 끝난다.
    [TestMethod]
    public void CorrectionSendsTheCorrectedPositionRightAway()
    {
        var corrections = new MoveCorrection();
        var sent = new List<(PacketId Id, byte[] Body)>();

        var corrected = corrections.OnCorrect(Correct(120f, 50f, MoveReject.TooFast), (id, body) => sent.Add((id, body)));

        Assert.AreEqual((120f, 50f, MoveReject.TooFast), corrected);
        Assert.AreEqual(1, sent.Count, "받자마자 한 번");
        Assert.AreEqual(PacketId.C2ZMove, sent[0].Id);
        CollectionAssert.AreEqual(Packets.Move(120f, 50f), sent[0].Body, "보정 좌표 그대로");

        var broken = Correct(1f, 2f, MoveReject.TooFar);
        Assert.IsNull(corrections.OnCorrect(broken.AsSpan(0, broken.Length - 1), (id, body) => sent.Add((id, body))));
        Assert.IsNull(corrections.OnCorrect(Correct(float.NaN, 2f, MoveReject.TooFar), (id, body) => sent.Add((id, body))));
        Assert.AreEqual(1, sent.Count, "옮기지 않으면 보내지도 않는다");
    }

    // 깨진 본문·유한하지 않은 좌표로는 옮기지 않는다(내 캐릭터가 NaN 으로 사라지지 않게).
    [TestMethod]
    public void BrokenOrNonFiniteCorrectionIsIgnored()
    {
        var corrections = new MoveCorrection();
        var full = Correct(1f, 2f, MoveReject.TooFar);

        Assert.IsNull(corrections.OnCorrect(full.AsSpan(0, full.Length - 1), Ignore));
        Assert.IsNull(corrections.OnCorrect(Correct(float.NaN, 2f, MoveReject.TooFar), Ignore));
        Assert.IsNull(corrections.OnCorrect(Correct(1f, float.PositiveInfinity, MoveReject.TooFar), Ignore));
        Assert.AreEqual(0, corrections.Total);
        Assert.AreEqual(string.Empty, corrections.Describe());
    }

    // 프레임이 2초 멈췄다 돌아와도 한 걸음은 0.1초치다(기사 30 x 2초 = 60 이면 서버 예산 상한 36 을 넘어 TooFast).
    [TestMethod]
    public void FrameHitchDoesNotBecomeOneLongStep()
    {
        Assert.AreEqual(MoveCorrection.MaxStepSeconds, MoveCorrection.ClampStepSeconds(2f));
        Assert.AreEqual(1f / 60f, MoveCorrection.ClampStepSeconds(1f / 60f), "평소 프레임은 그대로");
        Assert.AreEqual(0f, MoveCorrection.ClampStepSeconds(-1f));
        Assert.IsTrue(30f * MoveCorrection.ClampStepSeconds(2f) < 30f * 1.2f * 1.0f, "서버 예산 상한(속도 x 1.2 x 1초) 안");
    }
}
