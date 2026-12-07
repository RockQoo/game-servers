#include "pch.h"
#include "App/GatewayConfig.h"

#include "Server/Core/Src/Base/ConfigFile.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"

GatewayConfig LoadConfig(const std::string& path)
{
    const auto file = Core::ConfigFile::Load(path);
    if (!file.IsLoaded())
    {
        LOG.Warning(ELogCategory::General, "설정 파일이 없어 기본값으로 뜬다").KV("Path", path);
    }

    GatewayConfig config{};
    config.clientPort = file.GetPort("client_port", config.clientPort);
    config.worldHost = file.GetString("world_host", config.worldHost);
    config.worldPort = file.GetPort("world_port", config.worldPort);
    config.ioThreadCount = file.GetSize("io_threads", config.ioThreadCount);

    // 최소는 Common 상수(Shared/Schema/limit.yml)다. CodeGen 은 패킷 예산(상한대로 채운 본문)을, 콘텐츠는 바이트 예산(입장 우편 자르기 등)을
    // 컴파일 시간에 그 상수로 계산하므로, 설정이 상수보다 작으면 검사를 통과한 패킷이 받는 쪽에서 끊긴다. 그래서 설정은 올릴 수만 있다
    // (상수 밑이면 ConfigFile::GetInt64 가 기동을 멈춘다). 위는 Common::kMaxConfigBodyBytes(64MB).
    config.maxClientBodyBytes = static_cast<uint32_t>(file.GetInt64("packet.max_client_body_bytes", config.maxClientBodyBytes,
        static_cast<int64_t>(Common::kMaxClientSendBodyBytes), Common::kMaxConfigBodyBytes));
    config.maxBodyBytes = static_cast<uint32_t>(file.GetInt64("packet.max_body_bytes", config.maxBodyBytes,
        static_cast<int64_t>(Common::kMaxFrameBodyBytes), Common::kMaxConfigBodyBytes));
    // 클라이언트에게 받은 본문은 릴레이 봉투(10)를 씌워 World 링크(보내기 상한 max_body_bytes)로 넘기고, World 는 로그인한 사람의 게임 패킷을
    // 사람 단위 봉투(18)로 다시 싸 Zone 링크로 넘긴다. 그 길의 어느 홉에서라도 봉투까지 들어가지 않으면 받아 놓고 넘기지 못한 채 버리게 되므로
    // (클라이언트는 응답 없이 기다린다) 가장 큰 봉투로 기동 때 멈춘다. Gateway 는 World·Zone 설정을 볼 수 없으니 짝 서버끼리 max_body_bytes 가
    // 같다는 전제(gateway.cfg 주석)를 둔다.
    // 클라이언트 원본을 싸는 봉투는 지금 둘뿐이다: 릴레이 봉투(G2W, kRelayEnvelopeBytes)와 사람 단위 봉투(W2Z, kPlayerStreamEnvelopeBytes).
    // 사람 단위 봉투는 정의가 '8 + 릴레이 봉투'라 언제나 더 크므로 둘을 비교하는 단언은 두지 않는다(늘 참이라 아무것도 막지 못한다).
    // **클라이언트 원본을 더 큰 봉투로 싸는 길이 새로 생기면 여기 kLargestEnvelope 를 고친다**(RelayEnvelope.h 의 사람 단위 봉투 주석에도 적었다).
    constexpr auto kLargestEnvelope = Common::kPlayerStreamEnvelopeBytes;
    if (static_cast<uint64_t>(config.maxClientBodyBytes) + kLargestEnvelope > config.maxBodyBytes)
    {
        throw std::runtime_error(std::format("packet.max_client_body_bytes({}) + 사람 단위 봉투({}) 가 packet.max_body_bytes({}) 보다 크다",
                                             config.maxClientBodyBytes, kLargestEnvelope, config.maxBodyBytes));
    }

    // 접속 직후 첫 패킷 시간 초과. 0 = 끈다, 그 밖은 kMinLoginTimeout(로비 ping 주기 + 1초) ~ 10분. 검사 주기는 100ms ~ 1분이고 시한 이하.
    // 범위 하나로 "0 또는 최소 이상"을 적을 수 없어 0 ~ 최대로 읽고 최소는 따로 본다(어기면 다른 범위 밖 값처럼 기동을 멈춘다).
    config.loginTimeout = std::chrono::milliseconds{
        file.GetInt64("client.login_timeout_ms", config.loginTimeout.count(), 0, 600'000)};
    config.loginCheckInterval = std::chrono::milliseconds{
        file.GetInt64("client.login_check_interval_ms", config.loginCheckInterval.count(), 100, 60'000)};
    if (config.loginTimeout > std::chrono::milliseconds::zero())
    {
        // 그보다 짧으면 로그인 패킷을 보내기도 전에(또는 로그인을 못 보낸 클라이언트의 첫 ping 전에) 정상 클라이언트가 끊긴다(리뷰 C1-03).
        if (config.loginTimeout < kMinLoginTimeout)
        {
            throw std::runtime_error(std::format(
                "client.login_timeout_ms({}) 는 0(끔)이거나 {} 이상이어야 한다(클라이언트 로비 ping 주기 {}ms + 1초)",
                config.loginTimeout.count(), kMinLoginTimeout.count(), Common::kLobbyPingIntervalMs));
        }
        if (config.loginCheckInterval > config.loginTimeout)
        {
            throw std::runtime_error(std::format("client.login_check_interval_ms({}) 가 client.login_timeout_ms({}) 보다 길다",
                                                 config.loginCheckInterval.count(), config.loginTimeout.count()));
        }
    }
    config.tcpKeepAlive.idle = std::chrono::milliseconds{
        file.GetInt64("client.tcp_keepalive_idle_ms", config.tcpKeepAlive.idle.count(), 0, 3'600'000)};
    config.tcpKeepAlive.interval = std::chrono::milliseconds{
        file.GetInt64("client.tcp_keepalive_interval_ms", config.tcpKeepAlive.interval.count(), 100, 600'000)};
    config.perfInterval = file.GetMillisecondsOrOff("intervals.perf_ms", config.perfInterval, Core::kMinPerfInterval, Core::kMaxPerfInterval);
    config.countAllocs = file.GetInt64("perf.count_allocs", config.countAllocs ? 1 : 0, 0, 1) != 0;

    file.WarnUnusedKeys();

    return config;
}

Core::PacketLimits ClientPortLimits(const GatewayConfig& config) noexcept
{
    return {.maxReceiveBody = config.maxClientBodyBytes, .maxSendBody = config.maxBodyBytes};
}

Core::PacketLimits WorldLinkLimits(const GatewayConfig& config) noexcept
{
    return {.maxReceiveBody = config.maxBodyBytes, .maxSendBody = config.maxBodyBytes};
}
