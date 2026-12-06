using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 생성 바이트 테스트(Gen/*BytesTests.cs, 원본 Shared/Schema/*.yml)가 부르는 확인. 같은 샘플·기대 바이트를 C++ 생성 테스트(ZoneTests 의
/// Src/Server/ZoneServer/Tests/Gen, <c>Tests::CheckWireBytes</c>)도 본다 -- 두 쪽이 생성기가 계산한 바이트와 같으면 서로도 같다.
/// </summary>
public static class PacketBytes
{
    public static void Check<T>(T sample, string expectedHex) where T : struct, IPacketData<T>
    {
        var expected = Convert.FromHexString(expectedHex);
        var written = Packets.ToBytes(sample);
        Assert.AreEqual(expectedHex, Convert.ToHexString(written), $"{typeof(T).Name}: 쓴 바이트");
        Assert.AreEqual(expected.Length, sample.GetWireSize(), $"{typeof(T).Name}: 잰 크기");

        Assert.IsTrue(Packets.TryRead<T>(expected, out var parsed), $"{typeof(T).Name}: 기대 바이트를 못 읽었다");
        Assert.AreEqual(expectedHex, Convert.ToHexString(Packets.ToBytes(parsed)), $"{typeof(T).Name}: 읽어 다시 쓴 바이트");
        if (expected.Length > 0)
        {
            Assert.IsFalse(Packets.TryRead<T>(expected.AsSpan(0, expected.Length - 1), out _), $"{typeof(T).Name}: 한 바이트 모자란데 읽혔다");
        }
    }
}

[TestClass]
public sealed class PacketLimitTests
{
    // 생성기(Tools/CodeGen WireModel.MaxBodySize)가 패킷 예산(상한대로 채운 본문이 한 프레임에 드는가)을 이 값으로 계산한다.
    [TestMethod]
    public void MaxBodySizeMatchesTheGenerator() =>
        Assert.AreEqual(8192, typeof(Packets).GetField(nameof(Packets.MaxBodySize))!.GetValue(null), "상수라 리플렉션으로 읽는다(항상 참 어설션 경고)");
}
