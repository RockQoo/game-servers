namespace GameClient.Net;

/// <summary>
/// 살아 있다는 알림(<see cref="Packets.C2WPing"/>)을 보낼 때를 정한다. 클라이언트(<c>Main</c>)와 부하 봇(<c>Bot</c>)이 같이 쓴다.
/// <list type="bullet">
/// <item>로비(접속 뒤 존에 들어가기 전: 로그인 대기·직업 선택) 3초 -- Gateway 의 접속 직후 첫 패킷 시간 초과(5초)보다 짧고,
/// World 의 무패킷 시간 초과(로그인 전에도 센다, 13초)에 여러 번 빠져도 남는다.</item>
/// <item>존 안 5초 -- World 의 무패킷 시간 초과(world.cfg keepalive.timeout_ms, 13초)에 한 번 빠져도 남는다
/// (두 번 빠지면 다음 ping 이 15초 뒤라 끊긴다).</item>
/// </list>
/// 주기의 원본은 <c>Shared/Schema/ping.yml</c>(<see cref="Packets.LobbyPingIntervalMs"/>·<see cref="Packets.ZonePingIntervalMs"/>)이고,
/// 서버 설정의 최소(Gateway 로비 주기 + 1초, World 존 주기 x 2 + 1초)도 같은 값에서 셈한다 -- 설정 하나로 정상 클라이언트가 끊기지 않게.
/// 다른 패킷을 보냈어도 주기는 그대로 센다(서버는 무엇이 오든 시각을 갱신하지만, 여기서 그것까지 따지면 화면마다 송신을 알려야 한다).
/// 응답은 없다. 시각은 부르는 쪽 시계(초)로 받는다 -- 테스트가 시간을 넣어 본다.
/// </summary>
public sealed class PingTimer
{
    public const double LobbyIntervalSeconds = Packets.LobbyPingIntervalMs / 1000.0;
    public const double ZoneIntervalSeconds = Packets.ZonePingIntervalMs / 1000.0;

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
