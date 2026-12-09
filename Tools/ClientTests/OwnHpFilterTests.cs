using GameClient.Net;

namespace ClientTests;

[TestClass]
public sealed class OwnHpFilterTests
{
    // 존 1 에서 물약을 먹은 HP(100)가 묶음에 남은 채 존 2 로 넘어가, 존 2 입장 HP(150) 뒤에 닿았다.
    [TestMethod]
    public void OwnHpFromThePreviousZoneIsDropped()
    {
        const uint entered = 2;
        Assert.IsTrue(OwnHpFilter.Accept(2, entered), "새 존 입장 HP");
        Assert.IsFalse(OwnHpFilter.Accept(1, entered), "옛 존 묶음은 버린다");
    }

    [TestMethod]
    public void OwnHpFromTheEnteredZoneIsAccepted()
    {
        Assert.IsTrue(OwnHpFilter.Accept(5, 5));
    }
}
