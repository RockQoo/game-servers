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

    file.WarnUnusedKeys();

    return config;
}
