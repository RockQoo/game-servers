#pragma once

#include "Server/Common/Gen/Limit.h"
#include "Server/Common/Gen/Ping.h"
#include "Server/Core/Src/Network/TcpKeepAlive.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

// 접속 직후 첫 패킷 시간 초과(client.login_timeout_ms)의 최소(0 = 끔은 따로 받는다). 첫 패킷은 접속 직후 로그인이 정상이고,
// 로그인을 보내지 못한 클라이언트도 첫 ping(접속 + 로비 주기, ping.yml)이 1초 여유 안에 닿아야 한다. 주기를 늘리면 같이 오른다.
inline constexpr std::chrono::milliseconds kMinLoginTimeout{Common::kLobbyPingIntervalMs + 1000};

struct GatewayConfig
{
    uint16_t clientPort{9000};
    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{9100};
    size_t ioThreadCount{2};

    // 프레임 본문 상한(바이트). 두 값의 쓰임:
    //   maxClientBodyBytes  클라이언트가 보내는 본문(= 클라이언트 포트에서 받는 것, packet.max_client_body_bytes, 기본 64KB)
    //   maxBodyBytes        그 밖 전부(World 링크 양방향 + 클라이언트에게 보내는 것, packet.max_body_bytes, 기본 1MB)
    // 최소는 각각 Common::kMaxClientSendBodyBytes·kMaxFrameBodyBytes(GatewayConfig.cpp 주석).
    // maxClientBodyBytes + 사람 단위 봉투(Common::kPlayerStreamEnvelopeBytes, 18) ≤ maxBodyBytes 여야 한다(받은 본문을 릴레이 봉투에 싸 World 로,
    // World 가 다시 사람 단위 봉투에 싸 Zone 으로 넘기므로 그 길에서 가장 큰 봉투로 본다, 어기면 기동을 멈춘다).
    // 그래서 maxClientBodyBytes 의 실제 끝은 범위 최대(64MB)가 아니라 maxBodyBytes - 18 이다.
    uint32_t maxClientBodyBytes{static_cast<uint32_t>(Common::kMaxClientSendBodyBytes)};
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};

    // 접속 직후 첫 패킷 시간 초과(client.login_timeout_ms, 0 = 끈다, 그 밖은 kMinLoginTimeout 이상)와 그 검사 주기(client.login_check_interval_ms, 시한 이하).
    // **Gateway 가 하는 시간 판단은 이것뿐이다** -- 첫 패킷 뒤의 무패킷 시간 초과(로그인 전·뒤)는 World 가 판단해 끊기를 지시한다(world.cfg keepalive.*).
    std::chrono::milliseconds loginTimeout{5000};
    std::chrono::milliseconds loginCheckInterval{500};

    // 클라이언트 소켓 TCP keepalive(client.tcp_keepalive_idle_ms·tcp_keepalive_interval_ms, idle 0 = 끈다). 60초 조용하면 5초 간격으로 탐침(Windows 기본 10회, 응답이 없으면 약 110초 뒤 OS 가 끊는다 -- WinsockExtensions.cpp SetKeepAlive 주석).
    // 애플리케이션 ping 이 닿지 않는 반쯤 열린 연결(상대 장비가 사라짐)을 OS 가 정리하게 하는 마지막 그물이다.
    Core::TcpKeepAlive tcpKeepAlive{.idle = std::chrono::milliseconds{60000}, .interval = std::chrono::milliseconds{5000}};

    // 부하 측정 지표 주기(intervals.perf_ms, README "부하 측정"). 0 = 끔(기본), 켜면 100~60000(Core::kMinPerfInterval~kMaxPerfInterval). 켜면 [Perf] 줄을 이 주기로 남기고 할당 계수기도 켠다.
    std::chrono::milliseconds perfInterval{0};
    // 할당 계수기(perf.count_allocs, 1 기본). perf_ms 가 0 이면 이 값과 상관없이 끈다. 0 이면 [Perf] 줄은 찍되 위치별 할당은 세지 않는다
    // (계수기 자체의 비용을 빼고 재고 싶을 때).
    bool countAllocs{true};
};

// 설정 파일을 읽어 GatewayConfig 하나를 만든다.
//
// **기본값은 위 구조체에만 적는다** -- 읽는 쪽이 구조체의 현재 값을 그대로
// fallback 으로 넘기므로, 기본값이 두 군데에 적혀 갈리는 일이 없다.
// 없는 키는 기본값, 틀린 값(정수가 아니거나 범위 밖)은 예외로 기동을 멈춘다(ConfigFile::GetInt64).
// 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] GatewayConfig LoadConfig(const std::string& path);

// 포트·링크마다 Core 에 넘기는 본문 상한(GatewayApp::Run 이 AddListener/AddConnector 에 준다, GatewayTests 가 값을 본다).
//   ClientPortLimits  클라이언트 포트: 받기 maxClientBodyBytes(클라이언트가 보내는 것), 보내기 maxBodyBytes
//                     (World 에서 받은 것을 봉투만 벗겨 넘기므로 World 링크 받기와 같은 상한)
//   WorldLinkLimits   World 링크: 양방향 maxBodyBytes
[[nodiscard]] Core::PacketLimits ClientPortLimits(const GatewayConfig& config) noexcept;
[[nodiscard]] Core::PacketLimits WorldLinkLimits(const GatewayConfig& config) noexcept;
