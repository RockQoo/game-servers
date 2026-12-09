#include "pch.h"
#include "App/WorldConfig.h"

#include "Server/Core/Src/Base/ConfigFile.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Common/Src/ContentLimit.h"

namespace
{
    // std::getenv 는 /sdl 에서 C4996 이다. length 는 널 문자를 포함해 값이 있으면 2 이상이다.
    [[nodiscard]] std::optional<std::string> ReadEnv(const char* name)
    {
        char buffer[1024]{};
        size_t length = 0;
        if (getenv_s(&length, buffer, sizeof(buffer), name) == 0 && length > 1)
        {
            return std::string(buffer);
        }
        return std::nullopt;
    }
}

WorldConfig LoadConfig(const std::string& path)
{
    const auto file = Core::ConfigFile::Load(path);
    if (!file.IsLoaded())
    {
        LOG.Warning(ELogCategory::General, "설정 파일이 없어 기본값으로 뜬다").KV("Path", path);
    }

    WorldConfig config{};
    config.gatewayPort = file.GetPort("ports.gateway", config.gatewayPort);
    config.zonePort = file.GetPort("ports.zone", config.zonePort);
    config.botPort = file.GetPort("ports.bot", config.botPort);
    config.offlineTicketTtl = std::chrono::milliseconds{
        file.GetInt64("offline.ticket_ttl_ms", config.offlineTicketTtl.count(), 1000, 600'000)};
    config.dataDir = file.GetString("data.dir", config.dataDir);
    config.bindAddress = file.GetString("ports.bind_address", config.bindAddress);
    config.ioThreadCount = file.GetSize("io_threads", config.ioThreadCount);

    // 최소는 Common 상수다: CodeGen·콘텐츠가 컴파일 시간에 그 상수로 예산을 계산하므로 설정이 더 작으면
    // 검사를 통과한 패킷이 받는 쪽에서 끊긴다. 그래서 설정은 올릴 수만 있다.
    config.maxBodyBytes = static_cast<uint32_t>(file.GetInt64("packet.max_body_bytes", config.maxBodyBytes,
        static_cast<int64_t>(Common::kMaxFrameBodyBytes), Common::kMaxConfigBodyBytes));

    // 실제 병렬도는 스레드 수가 아니라 서로 다른 ownerId 수(접속자 수만큼)로 정해진다.
    config.basicThreadCount = file.GetSize("basic_threads", config.basicThreadCount);

    // DB 스레드 하나에 커넥션 하나다.
    config.dbThreadCount = file.GetSize("db_threads", config.dbThreadCount);

    // Zone 과 같은 키 이름이다: 갈리면 한쪽만 바꿔 놓고 양쪽을 바꿨다고 착각한다.
    config.channelCapacity = static_cast<int32_t>(
        std::clamp<size_t>(file.GetSize("channels.capacity", static_cast<size_t>(config.channelCapacity)), 1, 1'000'000));
    config.statsDumpInterval =
        file.GetMilliseconds("intervals.stats_dump_ms", config.statsDumpInterval);
    config.perfInterval = file.GetMillisecondsOrOff("intervals.perf_ms", config.perfInterval, Core::kMinPerfInterval, Core::kMaxPerfInterval);
    config.countAllocs = file.GetInt64("perf.count_allocs", config.countAllocs ? 1 : 0, 0, 1) != 0;

    config.dbMaxAttempts = static_cast<int32_t>(file.GetInt64("db.max_attempts", config.dbMaxAttempts, 1, 10));

    // 글자 수 상한 32 = DB 컬럼 NVARCHAR(32)(LoginLimits 주석).
    auto& login = config.login;
    login.maxNameBytes = static_cast<size_t>(
        file.GetInt64("login.max_name_bytes", static_cast<int64_t>(login.maxNameBytes), 1, 4096));
    login.maxNameChars = static_cast<size_t>(
        file.GetInt64("login.max_name_chars", static_cast<int64_t>(login.maxNameChars), 1,
                      static_cast<int64_t>(LoginLimits::kMaxNameCharsLimit)));
    login.maxPasswordBytes = static_cast<size_t>(
        file.GetInt64("login.max_password_bytes", static_cast<int64_t>(login.maxPasswordBytes), 1, 4096));
    login.maxOfflineTokenFailures = static_cast<size_t>(
        file.GetInt64("login.max_offline_token_failures", static_cast<int64_t>(login.maxOfflineTokenFailures), 1, 1000));

    // 범위 하나로 "0(끔) 또는 최소 이상"을 적을 수 없어 0 ~ 최대로 읽고 최소는 따로 본다.
    auto& keepAlive = config.keepAlive;
    keepAlive.timeout = std::chrono::milliseconds{
        file.GetInt64("keepalive.timeout_ms", keepAlive.timeout.count(), 0, 3'600'000)};
    keepAlive.checkInterval = std::chrono::milliseconds{
        file.GetInt64("keepalive.check_interval_ms", keepAlive.checkInterval.count(), 100, 60'000)};
    if (keepAlive.timeout > std::chrono::milliseconds::zero())
    {
        // 더 짧으면 서 있는 정상 클라이언트가 존 ping 하나만 빠지거나 늦어도 끊긴다.
        if (keepAlive.timeout < kMinKeepAliveTimeout)
        {
            throw std::runtime_error(std::format(
                "keepalive.timeout_ms({}) 는 0(끔)이거나 {} 이상이어야 한다(클라이언트 존 ping 주기 {}ms 의 두 배 + 1초)",
                keepAlive.timeout.count(), kMinKeepAliveTimeout.count(), Common::kZonePingIntervalMs));
        }
        // 끊기는 시각이 timeout ~ timeout + 주기라 주기가 더 길면 두 배 넘게 늦는다.
        if (keepAlive.checkInterval > keepAlive.timeout)
        {
            throw std::runtime_error(std::format("keepalive.check_interval_ms({}) 가 keepalive.timeout_ms({}) 보다 길다",
                                                 keepAlive.checkInterval.count(), keepAlive.timeout.count()));
        }
    }

    file.WarnUnusedKeys();

    // 설정 파일이 아니라 환경 변수로 덮는다: cfg 는 커밋되는 파일이라 실제 값이 들어가면 공개된다.
    if (const auto connectionString = ReadEnv("GAME_SERVERS_DB_CONN"))
    {
        config.dbConnectionString = *connectionString;
        LOG.Info(ELogCategory::General, "DB 연결 문자열을 환경 변수에서 로드");
    }

    return config;
}
