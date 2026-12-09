using GameClient.Net;

namespace ClientTests;

[TestClass]
public sealed class MpOrderTests
{
    // 기술 통지(27, 순번 5)를 회복 통지(30, 순번 7)보다 늦게 받아도 30 이 남는다. MP 가 가득이라 다음 회복 통지는 없다.
    [TestMethod]
    public void OlderNotifyThatArrivesLateIsDropped()
    {
        var order = new MpOrder();
        order.Reset(1);
        Assert.IsTrue(order.Accept(1, 7));
        Assert.IsFalse(order.Accept(1, 5), "늦게 닿은 옛 값");
        Assert.IsTrue(order.Accept(1, 7), "같은 순번은 같은 값이라 받아도 된다");
        Assert.IsTrue(order.Accept(1, 8));
    }

    [TestMethod]
    public void NewZoneStartsAgainFromZero()
    {
        var order = new MpOrder();
        order.Reset(1);
        Assert.IsTrue(order.Accept(1, 40));
        order.Reset(2);
        Assert.IsTrue(order.Accept(2, 3), "입장 통지 뒤의 첫 통지는 옛 존보다 작아도 받는다");
        Assert.IsFalse(order.Accept(2, 2), "그 뒤로는 새 존 순번으로 비교한다");
    }

    // 옛 존 통지(순번 500)가 새 존 입장 MP(순번 1) 뒤에 닿아도 새 존 통지를 막지 않는다.
    [TestMethod]
    public void LateNotifyFromThePreviousZoneDoesNotBlockTheNewZone()
    {
        var order = new MpOrder();
        order.Reset(2);
        Assert.IsTrue(order.Accept(2, 1));
        Assert.IsFalse(order.Accept(1, 500), "옛 존 통지");
        Assert.IsTrue(order.Accept(2, 2), "새 존의 다음 통지");
    }

    [TestMethod]
    public void WrapAroundIsComparedByDifference()
    {
        var order = new MpOrder();
        order.Reset(1);
        Assert.IsTrue(order.Accept(1, uint.MaxValue));
        Assert.IsTrue(order.Accept(1, 0), "넘쳐 0 이 된 것은 더 새 값");
        Assert.IsFalse(order.Accept(1, uint.MaxValue));
    }
}
