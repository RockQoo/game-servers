#pragma once

#include "Server/Common/Gen/Limit.h"
#include "Server/Common/Gen/Ping.h"
#include "Server/Core/Src/Network/TcpKeepAlive.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

// 로그인을 못 보낸 클라이언트도 첫 ping(접속 + 로비 주기, ping.yml)이 1초 여유 안에 닿아야 한다. 주기를 늘리면 같이 오른다.
inline constexpr std::chrono::milliseconds kMinLoginTimeout{Common::kLobbyPingIntervalMs + 1000};

struct GatewayConfig
{
    static constexpr uint16_t kDefaultClientPort = 9000;
    static constexpr uint16_t kDefaultWorldPort = 9100;
    static constexpr std::chrono::milliseconds kDefaultLoginTimeout{5000};
    static constexpr std::chrono::milliseconds kDefaultLoginCheckInterval{500};
    static constexpr std::chrono::milliseconds kDefaultTcpKeepAliveIdle{60000};
    static constexpr std::chrono::milliseconds kDefaultTcpKeepAliveInterval{5000};

    uint16_t clientPort{kDefaultClientPort};
    std::string worldHost{"127.0.0.1"};
    uint16_t worldPort{kDefaultWorldPort};
    size_t ioThreadCount{2};

    // maxClientBodyBytes = 클라이언트 포트에서 받는 것, maxBodyBytes = 그 밖 전부(World 링크 양방향 + 클라이언트에게
    // 보내기). maxClientBodyBytes + 사람 단위 봉투(18) ≤ maxBodyBytes 여야 기동한다(GatewayConfig.cpp). 그래서 실제
    // 끝은 64MB 가 아니라 maxBodyBytes - 18.
    uint32_t maxClientBodyBytes{static_cast<uint32_t>(Common::kMaxClientSendBodyBytes)};
    uint32_t maxBodyBytes{static_cast<uint32_t>(Common::kMaxFrameBodyBytes)};

    // Gateway 가 하는 시간 판단은 접속 직후 첫 패킷 하나뿐이다. 그 뒤 무패킷 시간 초과는 World 가 판단해 끊기를 지시한다.
    std::chrono::milliseconds loginTimeout{kDefaultLoginTimeout};
    std::chrono::milliseconds loginCheckInterval{kDefaultLoginCheckInterval};

    // ping 이 닿지 않는 반쯤 열린 연결을 OS 가 정리하게 하는 마지막 그물(약 110초 뒤, WinsockExtensions.cpp TrySetKeepAlive).
    Core::TcpKeepAlive tcpKeepAlive{.idle = kDefaultTcpKeepAliveIdle, .interval = kDefaultTcpKeepAliveInterval};

    // 0 = 끔
    std::chrono::milliseconds perfInterval{0};
    // perf_ms 가 0 이면 이 값과 상관없이 끈다. 0 이면 [Perf] 줄은 찍되 위치별 할당은 세지 않는다(계수기 비용을 빼고 잴 때).
    bool shouldCountAllocs{true};
};

// 기본값은 위 구조체에만 적는다: 읽는 쪽이 구조체의 현재 값을 fallback 으로 넘긴다.
// 틀린 값은 예외로 기동을 멈추고, 오타 키는 WarnUnusedKeys 가 알린다.
[[nodiscard]] GatewayConfig LoadConfig(const std::string& path);

// 클라이언트 포트의 보내기가 maxBodyBytes 인 이유: World 에서 받은 것을 봉투만 벗겨 넘기므로 World 링크 받기와 같아야 한다.
[[nodiscard]] Core::PacketLimits ClientPortLimits(const GatewayConfig& config) noexcept;
[[nodiscard]] Core::PacketLimits WorldLinkLimits(const GatewayConfig& config) noexcept;
