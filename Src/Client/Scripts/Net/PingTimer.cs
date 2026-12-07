namespace GameClient.Net;

/// <summary>
/// 살아 있다는 알림(<see cref="Packets.C2WPing"/>)을 보낼 때를 정한다. 클라이언트(<c>Main</c>)와 부하 봇(<c>Bot</c>)이 같이 쓴다.
/// <list type="bullet">
/// <item>로비(접속 뒤 존에 들어가기 전: 로그인 대기·직업 선택) 3초 -- Gateway 의 접속 직후 첫 패킷 시간 초과(5초)보다 짧다.</item>
/// <item>존 안 5초 -- World 의 로그인 뒤 무패킷 시간 초과(world.cfg keepalive.timeout_ms, 13초)에 두 번 빠져도 남는다.</item>
/// </list>
/// 다른 패킷을 보냈어도 주기는 그대로 센다(서버는 무엇이 오든 시각을 갱신하지만, 여기서 그것까지 따지면 화면마다 송신을 알려야 한다).
/// 응답은 없다. 시각은 부르는 쪽 시계(초)로 받는다 -- 테스트가 시간을 넣어 본다.
/// </summary>
public sealed class PingTimer
{
    public const double LobbyIntervalSeconds = 3.0;
    public const double ZoneIntervalSeconds = 5.0;

    private double lastSentAt_;

    /// <param name="connectedAt">접속한 시각. 그 직후 로그인 패킷을 보내므로 첫 ping 은 한 주기 뒤다.</param>
    public PingTimer(double connectedAt) => lastSentAt_ = connectedAt;

    /// <summary>지금 보낼 때면 true 를 돌려주고 보낸 것으로 기록한다. 부르는 쪽은 true 일 때 C2WPing 을 보낸다.</summary>
    public bool Due(double now, bool inZone)
    {
        var interval = inZone ? ZoneIntervalSeconds : LobbyIntervalSeconds;
        if (now - lastSentAt_ < interval)
        {
            return false;
        }

        lastSentAt_ = now;
        return true;
    }
}
