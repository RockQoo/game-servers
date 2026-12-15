#include "pch.h"
#include "App/ZoneConfig.h"

#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Common/Src/ServerConfig.h"

namespace
{
    // 설정 키마다 받는 범위. 밖이면 기동을 멈춘다.
    constexpr int32_t kMaxUnitTickThreads = 64;
    constexpr size_t kMaxFarMoveTicks = 100;
    constexpr int32_t kMaxSpawnScale = 100;
    constexpr int32_t kMaxMoveStepLimit = 10'000;
    constexpr double kMaxMoveSpeedTolerance = 10.0;
    constexpr double kMinMoveBudgetMaxSec = 0.1;
    constexpr double kMaxMoveBudgetMaxSec = 60.0;
    constexpr int32_t kMaxMailCountLimit = 10'000;
    constexpr int32_t kMaxItemStackLimit = 1'000'000'000;
    constexpr int32_t kMaxRegenIntervalMs = 600'000;
    constexpr int32_t kMinRegenIntervalMs = 100;
    constexpr int32_t kMaxChatRatePerSec = 1'000;
    constexpr int32_t kMaxChatBurst = 1'000;
}

ZoneConfig LoadConfig(const std::string& path, std::vector<ZoneDef> zones)
{
    const auto file = Common::LoadConfigFile(path);

    ZoneConfig config{};
    config.zones = std::move(zones);

    config.worldHost = file.GetString("world_host", config.worldHost);
    config.worldPort = file.GetPort("world_port", config.worldPort);
    config.ioThreadCount = file.GetSize("io_threads", config.ioThreadCount);

    config.maxBodyBytes = Common::ReadMaxBodyBytes(file, "packet.max_body_bytes", config.maxBodyBytes,
                                                   static_cast<int64_t>(Common::kMaxFrameBodyBytes));

    config.lbThreadCount = file.GetSize("pools.lb_threads", config.lbThreadCount);
    config.basicThreadCount = file.GetSize("pools.basic_threads", config.basicThreadCount);
    config.broadcastThreadCount =
        file.GetSize("pools.broadcast_threads", config.broadcastThreadCount);
    config.unitTickThreadCount = static_cast<size_t>(file.GetInt64("pools.unit_tick_threads",
        static_cast<int64_t>(config.unitTickThreadCount), 0, kMaxUnitTickThreads));

    config.tickInterval = file.GetMilliseconds("intervals.tick_ms", config.tickInterval);
    config.fanoutFlushInterval =
        file.GetMilliseconds("intervals.fanout_flush_ms", config.fanoutFlushInterval);
    config.statsDumpInterval =
        file.GetMilliseconds("intervals.stats_dump_ms", config.statsDumpInterval);
    config.perfInterval = file.GetMillisecondsOrOff("intervals.perf_ms", config.perfInterval, Core::kMinPerfInterval,
                                                    Core::kMaxPerfInterval);
    config.shouldCountAllocs = file.GetInt64("perf.count_allocs", config.shouldCountAllocs ? 1 : 0, 0, 1) != 0;
    config.farMoveTicks = static_cast<uint32_t>(std::clamp(
        file.GetSize("intervals.far_move_ticks", config.farMoveTicks), size_t{1}, kMaxFarMoveTicks));

    config.dataDir = file.GetString("data.dir", config.dataDir);

    // 모르는 값은 기동을 멈춘다 -- 조용히 꺼진 채로 벤치를 돌리면 비교가 틀린다.
    const auto ghostRoute = file.GetString("ghost.route", "world");
    const auto ghostRouteValue = Core::FindEnum(kGhostRouteNames, ghostRoute);
    if (!ghostRouteValue)
    {
        throw std::runtime_error("ghost.route 는 world 또는 off 다: " + ghostRoute);
    }
    config.ghostRoute = *ghostRouteValue;

    const auto killGrant = file.GetString("loot.kill_grant", "all");
    const auto killGrantValue = Core::FindEnum(kKillLootGrantNames, killGrant);
    if (!killGrantValue)
    {
        throw std::runtime_error("loot.kill_grant 는 all·reflect·off 중 하나다: " + killGrant);
    }
    config.killLootGrant = *killGrantValue;

    config.spawnScale = static_cast<int32_t>(file.GetInt64("spawn.scale", config.spawnScale, 1, kMaxSpawnScale));

    auto& limits = config.limits;
    limits.maxMoveStep = static_cast<float>(
        file.GetInt64("move.max_step", static_cast<int64_t>(limits.maxMoveStep), 1, kMaxMoveStepLimit));
    // 1 아래면 정상 속도도 예산이 줄어 결국 거절된다.
    limits.moveSpeedTolerance = static_cast<float>(
        file.GetDouble("move.speed_tolerance", limits.moveSpeedTolerance, 1.0, kMaxMoveSpeedTolerance));
    limits.moveBudgetMaxSec = static_cast<float>(
        file.GetDouble("move.budget_max_sec", limits.moveBudgetMaxSec, kMinMoveBudgetMaxSec, kMaxMoveBudgetMaxSec));
    limits.maxMailCount = static_cast<size_t>(
        file.GetInt64("mail.max_count", static_cast<int64_t>(limits.maxMailCount), 1, kMaxMailCountLimit));
    limits.maxItemStack =
        static_cast<int32_t>(file.GetInt64("bag.max_stack", limits.maxItemStack, 1, kMaxItemStackLimit));
    // 틱(50ms)보다 짧으면 틱마다 차는 것과 같아 하한을 틱 근처에 둔다.
    limits.regenIntervalMs = file.GetInt64("regen.interval_ms", limits.regenIntervalMs, 0, kMaxRegenIntervalMs);
    if (limits.regenIntervalMs != 0 && limits.regenIntervalMs < kMinRegenIntervalMs)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                  std::format("regen.interval_ms 는 0(끔) 또는 100 이상이다: {}", limits.regenIntervalMs));
    }
    limits.chatRatePerSec = file.GetInt64("chat.rate_per_sec", limits.chatRatePerSec, 1, kMaxChatRatePerSec);
    limits.chatBurst = file.GetInt64("chat.burst", limits.chatBurst, 1, kMaxChatBurst);
    // 10년: "지금 + 기간" 덧셈이 넘치지 않게 하는 선이다.
    constexpr int64_t kMailDurationCeilingSec = 10LL * 365 * 24 * 60 * 60;
    limits.mailDurationMinSec = file.GetInt64("mail.duration_min_sec", limits.mailDurationMinSec, 1,
                                              kMailDurationCeilingSec);
    limits.mailDurationMaxSec = file.GetInt64("mail.duration_max_sec", limits.mailDurationMaxSec, 1,
                                              kMailDurationCeilingSec);
    if (limits.mailDurationMinSec > limits.mailDurationMaxSec)
    {
        throw std::runtime_error(std::format("mail.duration_min_sec({}) 가 mail.duration_max_sec({}) 보다 크다",
                                             limits.mailDurationMinSec, limits.mailDurationMaxSec));
    }

    file.WarnUnusedKeys();

    return config;
}
