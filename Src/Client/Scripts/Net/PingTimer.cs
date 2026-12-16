namespace GameClient.Net;

/// <summary>
/// 주기 원본은 <c>Shared/Schema/ping.yml</c>이고 서버 설정의 최소(Gateway 로비 주기 + 1초, World 존 주기 x 2 + 1초)도 같은 값에서 셈한다.
/// 로비 3초는 Gateway 첫 패킷 시간 초과(5초)보다 짧고, 존 안 5초는 World 무패킷 시간 초과(13초)에 한 번 빠져도 남는다(두 번이면 끊긴다).
/// 다른 패킷을 보냈어도 주기는 그대로 센다: 그것까지 따지면 화면마다 송신을 알려야 한다.
/// 시각은 부르는 쪽 시계(초)로 받는다: 테스트가 시간을 넣는다.
/// </summary>
public sealed class PingTimer
{
    public const double LobbyIntervalSeconds = Packets.LobbyPingIntervalMs / 1000.0;
    public const double ZoneIntervalSeconds = Packets.ZonePingIntervalMs / 1000.0;

    private double _lastSentAt;

    /// <param name="connectedAt">접속 직후 로그인 패킷을 보내므로 첫 ping 은 한 주기 뒤다.</param>
    public PingTimer(double connectedAt) => _lastSentAt = connectedAt;

    /// <summary>true 면 보낸 것으로 기록한다: 부르는 쪽이 C2WPing 을 보낸다.</summary>
    public bool TryTakePing(double now, bool isInZone)
    {
        var interval = isInZone ? ZoneIntervalSeconds : LobbyIntervalSeconds;
        if (now - _lastSentAt < interval)
        {
            return false;
        }

        _lastSentAt = now;
        return true;
    }
}
