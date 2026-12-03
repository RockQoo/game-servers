#include "pch.h"
#include "App/ZoneConfig.h"

#include "Server/Core/Src/Base/ConfigFile.h"
#include "Server/Core/Src/Base/CoreException.h"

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

    config.lbThreadCount = file.GetSize("pools.lb_threads", config.lbThreadCount);
    config.basicThreadCount = file.GetSize("pools.basic_threads", config.basicThreadCount);
    config.broadcastThreadCount =
        file.GetSize("pools.broadcast_threads", config.broadcastThreadCount);

    config.tickInterval = file.GetMilliseconds("intervals.tick_ms", config.tickInterval);
    config.fanoutFlushInterval =
        file.GetMilliseconds("intervals.fanout_flush_ms", config.fanoutFlushInterval);
    config.statsDumpInterval =
        file.GetMilliseconds("intervals.stats_dump_ms", config.statsDumpInterval);
    config.farMoveTicks = static_cast<uint32_t>(std::clamp(
        file.GetSize("intervals.far_move_ticks", config.farMoveTicks), size_t{1}, size_t{100}));

    // 존 하나에 너무 많이 세우면 입장 지점이 몬스터로 덮인다. 상한을 넘으면 상한까지만.
    constexpr size_t kMaxMonstersPerZone = 64;
    config.monstersPerZone = static_cast<int32_t>(std::min(
        file.GetSize("monsters.per_zone", static_cast<size_t>(config.monstersPerZone)), kMaxMonstersPerZone));

    file.WarnUnusedKeys();

    return config;
}
