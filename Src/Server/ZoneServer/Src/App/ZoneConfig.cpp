#include "pch.h"
#include "App/ZoneConfig.h"

#include "Server/Core/Src/Base/ConfigFile.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Common/Src/ContentLimit.h"

ZoneConfig LoadConfig(const std::string& path, std::vector<ZoneDef> zones)
{
    const auto file = Core::ConfigFile::Load(path);
    if (!file.IsLoaded())
    {
        LOG.Warning(ELogCategory::General, "설정 파일이 없어 기본값으로 뜬다").KV("Path", path);
    }

    ZoneConfig config{};
    config.zones = std::move(zones);

    config.worldHost = file.GetString("world_host", config.worldHost);
    config.worldPort = file.GetPort("world_port", config.worldPort);
    config.ioThreadCount = file.GetSize("io_threads", config.ioThreadCount);

    // 최소가 Common 상수인 이유: CodeGen 의 패킷 예산과 콘텐츠의 바이트 예산(입장 우편 자르기 등)을 컴파일 시간에 그 상수로
    // 계산하므로, 설정이 더 작으면 검사를 통과한 패킷이 받는 쪽에서 끊긴다. 그래서 설정은 올릴 수만 있다.
    config.maxBodyBytes = static_cast<uint32_t>(file.GetInt64("packet.max_body_bytes", config.maxBodyBytes,
        static_cast<int64_t>(Common::kMaxFrameBodyBytes), Common::kMaxConfigBodyBytes));

    config.lbThreadCount = file.GetSize("pools.lb_threads", config.lbThreadCount);
    config.basicThreadCount = file.GetSize("pools.basic_threads", config.basicThreadCount);
    config.broadcastThreadCount =
        file.GetSize("pools.broadcast_threads", config.broadcastThreadCount);
    config.unitTickThreadCount = static_cast<size_t>(file.GetInt64("pools.unit_tick_threads",
        static_cast<int64_t>(config.unitTickThreadCount), 0, 64));

    config.tickInterval = file.GetMilliseconds("intervals.tick_ms", config.tickInterval);
    config.fanoutFlushInterval =
        file.GetMilliseconds("intervals.fanout_flush_ms", config.fanoutFlushInterval);
    config.statsDumpInterval =
        file.GetMilliseconds("intervals.stats_dump_ms", config.statsDumpInterval);
    config.perfInterval = file.GetMillisecondsOrOff("intervals.perf_ms", config.perfInterval, Core::kMinPerfInterval, Core::kMaxPerfInterval);
    config.countAllocs = file.GetInt64("perf.count_allocs", config.countAllocs ? 1 : 0, 0, 1) != 0;
    config.farMoveTicks = static_cast<uint32_t>(std::clamp(
        file.GetSize("intervals.far_move_ticks", config.farMoveTicks), size_t{1}, size_t{100}));

    config.dataDir = file.GetString("data.dir", config.dataDir);

    // 모르는 값은 기동을 멈춘다 -- 조용히 꺼진 채로 벤치를 돌리면 비교가 틀린다.
    const auto ghostRoute = file.GetString("ghost.route", "world");
    if (ghostRoute == "world")
    {
        config.ghostRoute = ZoneConfig::EGhostRoute::World;
    }
    else if (ghostRoute == "off")
    {
        config.ghostRoute = ZoneConfig::EGhostRoute::Off;
    }
    else
    {
        throw std::runtime_error("ghost.route 는 world 또는 off 다: " + ghostRoute);
    }

    const auto killGrant = file.GetString("loot.kill_grant", "all");
    if (killGrant == "all")
    {
        config.killLootGrant = EKillLootGrant::All;
    }
    else if (killGrant == "reflect")
    {
        config.killLootGrant = EKillLootGrant::Reflect;
    }
    else if (killGrant == "off")
    {
        config.killLootGrant = EKillLootGrant::Off;
    }
    else
    {
        throw std::runtime_error("loot.kill_grant 는 all·reflect·off 중 하나다: " + killGrant);
    }

    config.spawnScale = static_cast<int32_t>(file.GetInt64("spawn.scale", config.spawnScale, 1, 100));

    auto& limits = config.limits;
    limits.maxMoveStep = static_cast<float>(
        file.GetInt64("move.max_step", static_cast<int64_t>(limits.maxMoveStep), 1, 10'000));
    // 1 아래면 정상 속도도 예산이 줄어 결국 거절된다.
    limits.moveSpeedTolerance = static_cast<float>(file.GetDouble("move.speed_tolerance", limits.moveSpeedTolerance, 1.0, 10.0));
    limits.moveBudgetMaxSec = static_cast<float>(file.GetDouble("move.budget_max_sec", limits.moveBudgetMaxSec, 0.1, 60.0));
    limits.maxMailCount = static_cast<size_t>(
        file.GetInt64("mail.max_count", static_cast<int64_t>(limits.maxMailCount), 1, 10'000));
    limits.maxItemStack = static_cast<int32_t>(file.GetInt64("bag.max_stack", limits.maxItemStack, 1, 1'000'000'000));
    // 틱(50ms)보다 짧으면 틱마다 차는 것과 같아 하한을 틱 근처에 둔다.
    limits.regenIntervalMs = file.GetInt64("regen.interval_ms", limits.regenIntervalMs, 0, 600'000);
    if (limits.regenIntervalMs != 0 && limits.regenIntervalMs < 100)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                  std::format("regen.interval_ms 는 0(끔) 또는 100 이상이다: {}", limits.regenIntervalMs));
    }
    limits.chatRatePerSec = file.GetInt64("chat.rate_per_sec", limits.chatRatePerSec, 1, 1'000);
    limits.chatBurst = file.GetInt64("chat.burst", limits.chatBurst, 1, 1'000);
    // 10년: "지금 + 기간" 덧셈이 넘치지 않게 하는 선이다.
    constexpr int64_t kMailDurationCeilingSec = 10LL * 365 * 24 * 60 * 60;
    limits.mailDurationMinSec = file.GetInt64("mail.duration_min_sec", limits.mailDurationMinSec, 1, kMailDurationCeilingSec);
    limits.mailDurationMaxSec = file.GetInt64("mail.duration_max_sec", limits.mailDurationMaxSec, 1, kMailDurationCeilingSec);
    if (limits.mailDurationMinSec > limits.mailDurationMaxSec)
    {
        throw std::runtime_error(std::format("mail.duration_min_sec({}) 가 mail.duration_max_sec({}) 보다 크다",
                                             limits.mailDurationMinSec, limits.mailDurationMaxSec));
    }

    file.WarnUnusedKeys();

    return config;
}
