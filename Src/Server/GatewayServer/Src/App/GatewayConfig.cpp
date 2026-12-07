#include "pch.h"
#include "App/GatewayConfig.h"

#include "Server/Core/Src/Base/ConfigFile.h"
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
    // 클라이언트에게 받은 본문은 릴레이 봉투를 씌워 World 링크(보내기 상한 max_body_bytes)로 넘긴다. 봉투까지 들어가지 않으면
    // 받아 놓고 넘기지 못한 채 버리게 되므로(클라이언트는 응답 없이 기다린다) 기동 때 멈춘다.
    if (static_cast<uint64_t>(config.maxClientBodyBytes) + Common::kRelayEnvelopeBytes > config.maxBodyBytes)
    {
        throw std::runtime_error(std::format("packet.max_client_body_bytes({}) + 릴레이 봉투({}) 가 packet.max_body_bytes({}) 보다 크다",
                                             config.maxClientBodyBytes, Common::kRelayEnvelopeBytes, config.maxBodyBytes));
    }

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
