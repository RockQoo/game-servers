using GameClient.Net;

namespace ClientTests;

/// <summary>패킷 읽기(<see cref="Packets"/>). 바이트 형식은 서버 <c>Common</c> 패킷의 <c>SERIALIZE_FIELDS</c> 순서와 같아야 한다.</summary>
[TestClass]
public sealed class ProtocolTests
{
    // Z2CAttackRejected: target(int64) + skill(1) + reason(1). 리뷰 C1-05 -- 기술 번호도 이 함수가 읽는다(바깥에서 오프셋으로 읽지 않는다).
    [TestMethod]
    public void AttackRejectedReadsTargetSkillAndReason()
    {
        byte[] body = [0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 6, 3];
        Assert.IsTrue(Packets.TryReadAttackRejected(body, out var target, out var skill, out var reason));
        Assert.AreEqual(0x0102030405060708L, target);
        Assert.AreEqual((byte)6, skill);
        Assert.AreEqual((byte)3, reason);
    }

    [TestMethod]
    public void AttackRejectedShortBodyFails()
    {
        Assert.IsFalse(Packets.TryReadAttackRejected(new byte[9], out _, out var skill, out _));
        Assert.AreEqual((byte)0, skill);
    }
}
