using GameClient.Net;

namespace ClientTests;

// C++ 생성 테스트(Tests::CheckWireBytes)도 같은 기대 바이트를 본다 -- 두 쪽이 생성기 값과 같으면 서로도 같다.
public static class PacketBytes
{
    public static void Check<T>(T sample, string expectedHex) where T : struct, IPacketData<T>
    {
        var expectedBytes = Convert.FromHexString(expectedHex);
        var writtenBytes = Packets.ToBytes(sample);
        Assert.AreEqual(expectedHex, Convert.ToHexString(writtenBytes), $"{typeof(T).Name}: 쓴 바이트");
        Assert.AreEqual(expectedBytes.Length, sample.GetWireSize(), $"{typeof(T).Name}: 잰 크기");

        Assert.IsTrue(Packets.TryRead<T>(expectedBytes, out var parsed), $"{typeof(T).Name}: 기대 바이트를 못 읽었다");
        Assert.AreEqual(expectedHex, Convert.ToHexString(Packets.ToBytes(parsed)), $"{typeof(T).Name}: 읽어 다시 쓴 바이트");
        if (expectedBytes.Length > 0)
        {
            Assert.IsFalse(Packets.TryRead<T>(expectedBytes.AsSpan(0, expectedBytes.Length - 1), out _),
                $"{typeof(T).Name}: 한 바이트 모자란데 읽혔다");
        }
    }
}

[TestClass]
public sealed class PacketLimitTests
{
    // 생성기가 패킷 예산을 이 두 상수로 계산한다. 서버 쪽은 WireBytesCheck.h 의 static_assert.
    [TestMethod]
    public void BodyLimitsMatchTheDecision()
    {
        Assert.AreEqual(65536, typeof(Packets).GetField(nameof(Packets.MaxClientSendBodyBytes))!.GetValue(null),
            "상수라 리플렉션으로 읽는다(항상 참 어설션 경고)");
        Assert.AreEqual(1048576, typeof(Packets).GetField(nameof(Packets.MaxFrameBodyBytes))!.GetValue(null));
        Assert.AreEqual(6, typeof(Packets).GetField(nameof(Packets.HeaderSize))!.GetValue(null),
            "헤더 [bodySize:4][id:2]");
    }
}
