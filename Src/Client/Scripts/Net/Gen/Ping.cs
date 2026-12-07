// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/ping.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class Packets
{
    /// <summary>
    /// 로비(접속 뒤 존에 들어가기 전: 로그인 대기·직업 선택) ping 주기(ms). 접속 직후 첫 패킷은 로그인이 정상이고, 로그인을 보내지 못한
    /// 클라이언트도 이 주기 뒤 첫 ping 이 Gateway 의 접속 직후 시간 초과(client.login_timeout_ms, 최소 = 이 값 + 1초) 안에 닿는다.
    /// </summary>
    public const int LobbyPingIntervalMs = 3000;

    /// <summary>
    /// 존 안 ping 주기(ms). 이 주기에서 한 번 빠져도 World 의 무패킷 시간 초과(keepalive.timeout_ms, 최소 = 이 값 x 2 + 1초)에 걸리지 않는다
    /// (다음 수신이 이 값 x 2 에 프레임·봇 틱만큼 더 늦어도 1초 여유 안이다). 기본 13초에서 두 번 빠지면 다음 수신이 15초 뒤라 끊긴다.
    /// 로비 주기보다 길다 -- World 의 시간 초과는 로그인 전·로비에도 같은 값이라, 존 주기로 셈한 최소가 로비도 덮는다.
    /// </summary>
    public const int ZonePingIntervalMs = 5000;
}
