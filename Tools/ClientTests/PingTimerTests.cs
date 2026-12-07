using GameClient.Net;

namespace ClientTests;

/// <summary>
/// 살아 있다는 알림(C2WPing) 주기(<see cref="PingTimer"/>): 로비 3초·존 안 5초. 서버 시간 초과(Gateway 접속 직후 5초, World 무패킷 13초 -- 로그인 전 포함)가
/// 이 주기에 기댄다. 시각(초)을 넣어 보내는 순간을 센다.
/// </summary>
[TestClass]
public sealed class PingTimerTests
{
    // from 부터 to 까지 step 초마다 Due 를 불러 true 가 나온 시각들.
    private static List<double> SentAt(PingTimer timer, double from, double to, bool inZone, double step = 0.1)
    {
        var sent = new List<double>();
        for (var i = 0; from + i * step <= to + 1e-9; i++)
        {
            var now = Math.Round(from + i * step, 3);
            if (timer.Due(now, inZone))
            {
                sent.Add(now);
            }
        }

        return sent;
    }

    [TestMethod]
    public void LobbySendsEveryThreeSecondsStartingOneIntervalAfterConnect()
    {
        var timer = new PingTimer(connectedAt: 10.0);
        CollectionAssert.AreEqual(new List<double> { 13.0, 16.0, 19.0 }, SentAt(timer, 10.0, 19.9, inZone: false));
    }

    [TestMethod]
    public void ZoneSendsEveryFiveSeconds()
    {
        var timer = new PingTimer(connectedAt: 0.0);
        CollectionAssert.AreEqual(new List<double> { 5.0, 10.0, 15.0 }, SentAt(timer, 0.0, 19.9, inZone: true));
    }

    // 로비에서 존으로 들어가면 마지막으로 보낸 때부터 존 주기(5초)로 센다.
    [TestMethod]
    public void EnteringTheZoneSwitchesToTheZoneIntervalFromTheLastPing()
    {
        var timer = new PingTimer(connectedAt: 0.0);
        CollectionAssert.AreEqual(new List<double> { 3.0 }, SentAt(timer, 0.0, 4.0, inZone: false));
        CollectionAssert.AreEqual(new List<double> { 8.0, 13.0 }, SentAt(timer, 4.1, 14.0, inZone: true));
    }

    // 주기가 서버 시간 초과보다 짧아야 끊기지 않는다(Gateway 접속 직후 5초·World 13초, gateway.cfg·world.cfg 기본값).
    // 설정을 바꿔도 지켜지게 서버가 기동 때 최소를 본다(로비 주기 + 1초, 존 주기 x 2 + 1초 -- C++ GatewayConfigTest·WorldConfigTest, 리뷰 C1-03).
    [TestMethod]
    public void IntervalsStayUnderTheServerTimeouts()
    {
        Assert.IsTrue(PingTimer.LobbyIntervalSeconds < 5.0);
        Assert.IsTrue(PingTimer.ZoneIntervalSeconds * 2 < 13.0);
    }
}
