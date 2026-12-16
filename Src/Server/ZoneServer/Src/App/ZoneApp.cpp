#include "pch.h"
#include "App/ZoneApp.h"

#include "Data/GameData.h"

#include "Server/Core/Src/Network/SendStats.h"

#include "Player/PlayerStreamHandler.h"
#include "Processor/BroadcastProcessor.h"
#include "Processor/ProcessorIds.h"
#include "Processor/TickProcessor.h"
#include "Processor/TimerProcessor.h"
#include "Processor/ZoneNetworkProcessor.h"
#include "Processor/ZoneProcessor.h"

#include "Server/Core/Src/Thread/WorkerPool.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

namespace
{
    // 하나로 고정한다: 늘리면 같은 주기 작업의 두 만기가 서로 다른 스레드에서 겹쳐 돌 수 있다.
    constexpr int32_t kTimerLaneCount = 1;
    // 종료 때 남은 송신이 빠졌는지 다시 보는 간격
    constexpr std::chrono::milliseconds kFlushPollInterval{10};
}

WorldOfAllZones WorldOfAllZones::From(const GameData& data) noexcept
{
    return WorldOfAllZones{WorldBoundsOf(data.GetAll<ZoneDef>())};
}

void ConfigureZone(Zone& zone, const ZoneConfig& config, const WorldOfAllZones& world)
{
    zone.SetFarMoveTicks(config.farMoveTicks);
    zone.SetGhostEnabled(config.ghostRoute != ZoneConfig::EGhostRoute::Off);
    zone.SetKillLootGrant(config.killLootGrant);
    auto limits = config.limits;
    limits.world = world.Bounds();
    zone.SetLimits(limits);

    // training_areas.csv 는 존 왼쪽 아래 기준이다.
    const auto& def = zone.GetDef();
    std::vector<Common::ZoneRect> trainingAreas;
    for (const auto& area : GetGameData().GetAll<TrainingAreaRow>())
    {
        if (area.zone == def.zoneId)
        {
            const auto x = def.xMin + area.x;
            const auto y = def.yMin + area.y;
            trainingAreas.push_back(
                Common::ZoneRect{x - area.halfWidth, x + area.halfWidth, y - area.halfHeight, y + area.halfHeight});
        }
    }
    zone.SetTrainingAreas(std::move(trainingAreas));
    zone.Perf().SetEnabled(config.perfInterval > std::chrono::milliseconds::zero());
}

ZoneApp::ZoneApp(ZoneConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
{
}

ZoneApp::~ZoneApp()
{
    // 레인이 소유한 프로세서가 이 App 의 멤버(_zones)를 참조하므로 레인을 먼저 버린다.
    Core::ProducerHolder::Instance().Shutdown();
}

void ZoneApp::InitProducerLanes(Core::ProducerHolder& producerHolder, const size_t zoneCount) const
{
    producerHolder.InitProducer(Core::EProducerType::Lb,
                                static_cast<int32_t>(_config.lbThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Basic,
                                static_cast<int32_t>(_config.basicThreadCount));

    // TICK 만 해시를 끈다: 주인(존 서수 0..N-1)과 레인 N 개가 1:1 이어야 한다. 켜면 두 존의 틱이 한 스레드로 합쳐질 수 있다.
    producerHolder.InitProducer(Core::EProducerType::Tick,
                                static_cast<int32_t>(TickLaneCount(zoneCount)), false);

    producerHolder.InitProducer(Core::EProducerType::Broadcast,
                                static_cast<int32_t>(_config.broadcastThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Timer, kTimerLaneCount);
}

void ZoneApp::InitProducers()
{
    auto& producerHolder = Core::ProducerHolder::Instance();

    const auto zoneCount = _config.zones.size();

    InitProducerLanes(producerHolder, zoneCount);

    const ZoneProducers producers{
        .lb = producerHolder.GetProducer(Core::EProducerType::Lb),
        .basic = producerHolder.GetProducer(Core::EProducerType::Basic),
        .tick = producerHolder.GetProducer(Core::EProducerType::Tick),
        .broadcast = producerHolder.GetProducer(Core::EProducerType::Broadcast),
    };
    auto* const timerProducer = producerHolder.GetProducer(Core::EProducerType::Timer);

    auto& ids = Ids();

    std::vector<Common::ZoneId> zoneIds;
    zoneIds.reserve(zoneCount);

    _unitTickPool = std::make_unique<Core::WorkerPool>(_config.unitTickThreadCount);
    _unitTickPool->Start("UnitTick");

    const auto world = WorldOfAllZones::From(GetGameData());
    _zones.reserve(zoneCount);
    for (size_t ordinal = 0; ordinal < zoneCount; ++ordinal)
    {
        const auto& def = _config.zones[ordinal];

        auto runtime = CreateZoneRuntime(def, world);
        const auto target = AddZoneLanes(runtime, def, ordinal, producers);

        ids.zones[def.zoneId] = target;
        zoneIds.push_back(def.zoneId);

        LogLaneAssignment(def, target, zoneCount);

        _zones.push_back(std::move(runtime));
    }

    auto timerOwned = std::make_unique<TimerProcessor>(std::move(zoneIds), _config.tickInterval,
                                                      _config.fanoutFlushInterval);
    _timerProcessor = timerOwned.get();
    ids.timer = timerProducer->AddProcessor(std::move(timerOwned));
}

ZoneApp::ZoneRuntime ZoneApp::CreateZoneRuntime(const ZoneDef& def, const WorldOfAllZones& world) const
{
    ZoneRuntime runtime{};
    runtime.worldLink = std::make_unique<Core::SessionHolder>();
    runtime.zone = std::make_shared<Zone>(def, *runtime.worldLink);
    ConfigureZone(*runtime.zone, _config, world);
    runtime.zone->SetUnitTickPool(_unitTickPool.get());

    SpawnZoneMonsters(*runtime.zone, def);
    runtime.handler = std::make_unique<W2ZHandler>(def, *runtime.worldLink);
    return runtime;
}

void ZoneApp::SpawnZoneMonsters(Zone& zone, const ZoneDef& def) const
{
    // scaled 가 이 블록에서 사라져도 된다: 목록은 세우는 데만 쓰고 몬스터는 행 주소(전역 GameData)만 든다.
    const auto* spawns = GetGameData().Get<ZoneSpawnList>(def.zoneId);
    std::optional<ZoneSpawnList> scaled;
    if (spawns != nullptr && _config.spawnScale > 1)
    {
        scaled = BuildScaledSpawnList(def);
        spawns = &*scaled;
    }
    if (spawns != nullptr)
    {
        zone.SpawnMonsters(spawns->monsters);
        for (const auto& fixed : spawns->fixedSpawns)
        {
            zone.SpawnMonsterAt(*fixed.spec,
                                Common::Position{def.xMin + fixed.offset.x, def.yMin + fixed.offset.y},
                                fixed.respawn, fixed.corpse);
        }
        LOG.Info(ELogCategory::Zone, "몬스터 고정 배치").KV("Zone", def.zoneId).KV("Count", spawns->fixedSpawns.size());
    }
}

ZoneSpawnList ZoneApp::BuildScaledSpawnList(const ZoneDef& def) const
{
    auto scaled = BuildZoneSpawnList(GetGameData(), GetGameData().GetAll<SpawnRow>(), def.zoneId, _config.spawnScale,
                                     [](const size_t index)
                                     {
                                         return std::format("spawns.csv {}번째 줄(spawn.scale)", index + 1);
                                     });
    LOG.Warning(ELogCategory::General,
                "spawn.scale 이 1 보다 커서 존 몬스터 상한(zones.csv max_monsters)을 보지 않는다"
                "(데모·부하용, 입장 지점이 덮일 수 있다)")
        .KV("Zone", def.zoneId)
        .KV("Scale", _config.spawnScale)
        .KV("Monsters", scaled.monsters.size() + scaled.fixedSpawns.size())
        .KV("MaxMonsters", GetGameData().Get<ZoneRow>(def.zoneId)->maxMonsters);
    return scaled;
}

ZoneLaneTarget ZoneApp::AddZoneLanes(const ZoneRuntime& runtime, const ZoneDef& def, const size_t ordinal,
                                     const ZoneProducers& producers) const
{
    ZoneLaneTarget target{};
    target.lb = producers.lb->AddProcessor(
        std::make_unique<ZoneNetworkProcessor>(def.zoneId, *runtime.worldLink));
    target.basic = producers.basic->AddProcessor(std::make_unique<ZoneProcessor>(runtime.zone));
    target.tick = producers.tick->AddProcessor(std::make_unique<TickProcessor>(runtime.zone));
    target.broadcast = producers.broadcast->AddProcessor(std::make_unique<BroadcastProcessor>(
        def.zoneId, *runtime.worldLink, _config.maxBodyBytes, runtime.zone->Perf()));

    target.tickOwner = ZoneTickOwner(ordinal);
    target.broadcastOwner = Core::OwnerId{static_cast<int64_t>(def.zoneId.Value())};
    return target;
}

// 레인 배정을 기동 때 찍는다: TICK 1:1 이 깨지면 증상이 "좀 느리다"뿐이라 레인 수 로그로는 못 찾는다.
void ZoneApp::LogLaneAssignment(const ZoneDef& def, const ZoneLaneTarget& target, const size_t zoneCount) const
{
    const auto tickLanes = TickLaneCount(zoneCount);
    LOG.Info(ELogCategory::General, "레인 배정")
        .KV("Zone", def.zoneId)
        .KV("TickOwner", target.tickOwner.value)
        .KV("TickLane", Core::LaneIndexOf(target.tickOwner, tickLanes, false))
        .KV("BroadcastOwner", target.broadcastOwner.value)
        .KV("BroadcastLane",
            Core::LaneIndexOf(target.broadcastOwner, _config.broadcastThreadCount, true));
}

void ZoneApp::Run()
{
    StartServices();
    StartMetrics();

    // 콜백은 OS 가 만든 스레드에서 돈다.
    _shutdownSignal.InstallStop([this] { Stop(); });
    LogStarted();

    {
        std::unique_lock lock(_stopMutex);
        _stopCondition.wait(lock, [this] { return _isStopRequested; });
    }

    StopServices();

    LOG.Info(ELogCategory::General, "ZoneServer 종료 완료");
    // 창 닫기 처리기가 이 표시를 기다렸다가 돌아가면 OS 가 바로 프로세스를 끝내므로 로그를 먼저 비운다.
    Core::Logger::Instance().Flush();
    _shutdownSignal.MarkFinished();
}

void ZoneApp::StartServices()
{
    // 레인보다 먼저: 표가 비어 있으면 클라이언트 패킷이 미등록으로 버려진다.
    PlayerStreamHandler::Init();

    // 부하 지표는 레인·연결보다 먼저 켠다(할당 계수기가 몬스터 배치부터 세고, 레인은 시작할 때 켜짐 표시를 읽는다).
    _metrics.Enable(_config.perfInterval, _config.shouldCountAllocs);

    InitProducers();
    Core::ProducerHolder::Instance().Start();

    // 존마다 연결을 따로 연다: 받은 소켓이 곧 존이라 존을 찾는 표가 필요 없다.
    for (auto& runtime : _zones)
    {
        _network.AddConnector(
            _config.worldHost, _config.worldPort, *runtime.handler,
            Core::PacketLimits{.maxReceiveBody = _config.maxBodyBytes, .maxSendBody = _config.maxBodyBytes});
    }
    _network.Start();

    // 레인이 돌기 시작한 뒤에 건다: 타이머가 만기를 TIMER 레인에 넣는다.
    _timerProcessor->Start();
}

void ZoneApp::StartMetrics()
{
    _metrics.Start(
        [this, lastBypass = _timerProcessor->TickBypassCount()](const std::chrono::nanoseconds elapsed) mutable
        {
            Core::ProducerHolder::Instance().LogPerf(elapsed);
            _network.LogPerf();
            const auto bypass = _timerProcessor->TickBypassCount();
            const auto bypassed = bypass - std::exchange(lastBypass, bypass);
            for (const auto& runtime : _zones)
            {
                runtime.zone->Perf().LogAndReset(runtime.zone->GetZoneId(), elapsed, bypassed);
            }
        },
        _config.statsDumpInterval,
        [this]
        {
            Core::ProducerHolder::Instance().LogStats();
            _network.LogStats();
        });
}

std::string ZoneApp::ZoneIdList() const
{
    std::string zoneIdList;
    for (const auto& def : _config.zones)
    {
        if (!zoneIdList.empty())
        {
            zoneIdList += ",";
        }
        zoneIdList += std::to_string(def.zoneId.Value());
    }
    return zoneIdList;
}

void ZoneApp::LogStarted() const
{
    LOG.Info(ELogCategory::General, "ZoneServer 대기 시작")
        .KV("ZoneIds", ZoneIdList())
        .KV("IoThreads", _config.ioThreadCount)
        .KV("LbLanes", _config.lbThreadCount)
        .KV("BasicLanes", _config.basicThreadCount)
        .KV("TickLanes", TickLaneCount(_config.zones.size()))
        .KV("BroadcastLanes", _config.broadcastThreadCount)
        .KV("UnitTickThreads", _config.unitTickThreadCount)
        .KV("TimerLanes", kTimerLaneCount)
        .KV("WorldHost", _config.worldHost).KV("WorldPort", _config.worldPort)
        .KV("TickMs", _config.tickInterval.count())
        .KV("GhostRoute", Core::NameOf(kGhostRouteNames, _config.ghostRoute))
        .KV("KillLootGrant", Core::NameOf(kKillLootGrantNames, _config.killLootGrant))
        .KV("SpawnScale", _config.spawnScale)
        .KV("PerfMs", _config.perfInterval.count())
        .KV("MaxMoveStep", _config.limits.maxMoveStep)
        .KV("MoveSpeedTolerance", _config.limits.moveSpeedTolerance)
        .KV("MoveBudgetMaxSec", _config.limits.moveBudgetMaxSec)
        .KV("MaxMailCount", _config.limits.maxMailCount)
        .KV("MaxItemStack", _config.limits.maxItemStack)
        .KV("MailDurationSec",
            std::format("{}~{}", _config.limits.mailDurationMinSec, _config.limits.mailDurationMaxSec));
}

// 일을 주는 쪽(타이머)부터 끊고 네트워크는 맨 나중이다: 레인이 마저 만든 UnitOfWork 스트림·결과가 World 로 나가야 한다.
void ZoneApp::StopServices()
{
    _metrics.Stop();
    if (_timerProcessor != nullptr)
    {
        _timerProcessor->Stop();
    }

    Core::ProducerHolder::Instance().Stop();
    _unitTickPool->Stop();

    // 상한 2초: 상대가 받지 않으면 끝이 없다.
    const auto flushDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (Core::SendStats::Instance().PendingFrames() > 0 && std::chrono::steady_clock::now() < flushDeadline)
    {
        std::this_thread::sleep_for(kFlushPollInterval);
    }

    _network.Stop();
    _network.Join();
}

void ZoneApp::Stop()
{
    {
        const std::lock_guard lock(_stopMutex);
        _isStopRequested = true;
    }
    _stopCondition.notify_one();
}
