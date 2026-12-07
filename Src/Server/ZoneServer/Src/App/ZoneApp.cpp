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

#include "Server/Core/Src/Timer/RepeatingTimer.h"

namespace
{
    // TIMER 레인의 레인 수. 만기 판정만 하는 레인이라 하나로 고정한다 -- 늘리면 같은 주기
    // 작업의 두 만기가 서로 다른 스레드에서 겹쳐 돌 수 있다.
    constexpr int32_t kTimerLaneCount = 1;
}

ZoneApp::ZoneApp(ZoneConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
{
}

ZoneApp::~ZoneApp()
{
    // 레인이 소유한 프로세서들이 이 App 의 멤버(_zones 의 링크와 세계)를 참조하므로, 레인을
    // 먼저 버려야 한다. Run() 이 정상 종료했다면 이미 Stop() 까지 끝난 상태다.
    Core::ProducerHolder::Instance().Shutdown();
}

void ZoneApp::InitProducers()
{
    auto& producerHolder = Core::ProducerHolder::Instance();

    const auto zoneCount = _config.zones.size();

    producerHolder.InitProducer(Core::EProducerType::Lb,
                                static_cast<int32_t>(_config.lbThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Basic,
                                static_cast<int32_t>(_config.basicThreadCount));

    // **TICK 만 해시를 끈다.** 주인이 존 서수 0..N-1 이고 레인이 N 개라 나머지 연산이
    // 항등이 되어 충돌이 0이다. 해시를 켜면 그 1:1이 깨져 두 존의 틱이 한 스레드로 합쳐진다.
    producerHolder.InitProducer(Core::EProducerType::Tick,
                                static_cast<int32_t>(TickLaneCount(zoneCount)), false);

    producerHolder.InitProducer(Core::EProducerType::Broadcast,
                                static_cast<int32_t>(_config.broadcastThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Timer, kTimerLaneCount);

    auto* const lbProducer = producerHolder.GetProducer(Core::EProducerType::Lb);
    auto* const basicProducer = producerHolder.GetProducer(Core::EProducerType::Basic);
    auto* const tickProducer = producerHolder.GetProducer(Core::EProducerType::Tick);
    auto* const broadcastProducer = producerHolder.GetProducer(Core::EProducerType::Broadcast);
    auto* const timerProducer = producerHolder.GetProducer(Core::EProducerType::Timer);

    auto& ids = Ids();

    std::vector<Common::ZoneId> zoneIds;
    zoneIds.reserve(zoneCount);

    _zones.reserve(zoneCount);
    for (size_t ordinal = 0; ordinal < zoneCount; ++ordinal)
    {
        const auto& def = _config.zones[ordinal];

        ZoneRuntime runtime{};
        runtime.worldLink = std::make_unique<Core::SessionHolder>();
        runtime.zone = std::make_shared<Zone>(def, *runtime.worldLink);
        runtime.zone->SetFarMoveTicks(_config.farMoveTicks);
        runtime.zone->SetGhostEnabled(_config.ghostRoute != ZoneConfig::EGhostRoute::Off);
        runtime.zone->SetKillLootGrant(_config.killLootGrant);
        runtime.zone->SetLimits(_config.limits);
        runtime.zone->Perf().SetEnabled(_config.perfInterval > std::chrono::milliseconds::zero());

        // 몬스터 배수(spawn.scale)가 1 보다 크면 그 배수로 이 존의 목록을 다시 만든다(존 상한 max_monsters 는 보지 않는다).
        // 목록은 여기서 세우는 데만 쓴다 -- 몬스터는 행 주소(전역 GameData)만 든다.
        const auto* spawns = GetGameData().Get<ZoneSpawnList>(def.zoneId);
        std::optional<ZoneSpawnList> scaled;
        if (spawns != nullptr && _config.spawnScale > 1)
        {
            scaled = BuildZoneSpawnList(GetGameData(), GetGameData().GetAll<SpawnRow>(), def.zoneId, _config.spawnScale,
                                        [](const size_t index) { return std::format("spawns.csv {}번째 줄(spawn.scale)", index + 1); });
            spawns = &*scaled;
            LOG.Warning(ELogCategory::General, "spawn.scale 이 1 보다 커서 존 몬스터 상한(zones.csv max_monsters)을 보지 않는다(데모·부하용, 입장 지점이 덮일 수 있다)")
                .KV("Zone", def.zoneId)
                .KV("Scale", _config.spawnScale)
                .KV("Monsters", spawns->monsters.size() + spawns->fixed.size())
                .KV("MaxMonsters", GetGameData().Get<ZoneRow>(def.zoneId)->maxMonsters);
        }
        if (spawns != nullptr)
        {
            runtime.zone->SpawnMonsters(spawns->monsters);
            for (const auto& fixed : spawns->fixed)
            {
                runtime.zone->SpawnMonsterAt(*fixed.spec, Common::Position{def.xMin + fixed.offset.x, def.yMin + fixed.offset.y},
                                             fixed.respawn);
            }
        }
        runtime.handler = std::make_unique<W2ZHandler>(def, *runtime.worldLink);

        // **담당 존마다 처리기가 네 벌이다.** 프로세서 객체의 소유권은 레인으로 넘어가고,
        // 여기 남는 것은 id 뿐이다 -- 보내는 쪽은 그 id 만 보고 객체를 모른다.
        ZoneLaneTarget target{};
        target.lb = lbProducer->AddProcessor(
            std::make_unique<ZoneNetworkProcessor>(def.zoneId, *runtime.worldLink));
        target.basic = basicProducer->AddProcessor(std::make_unique<ZoneProcessor>(runtime.zone));
        target.tick = tickProducer->AddProcessor(std::make_unique<TickProcessor>(runtime.zone));
        target.broadcast = broadcastProducer->AddProcessor(
            std::make_unique<BroadcastProcessor>(def.zoneId, *runtime.worldLink, _config.maxBodyBytes, runtime.zone->Perf()));

        // 주인은 서수에서 파생시킨다 -- 어디에도 저장하지 않으므로 갈릴 자리가 없다.
        target.tickOwner = ZoneTickOwner(ordinal);
        target.broadcastOwner = Core::OwnerId{static_cast<int64_t>(def.zoneId.Value())};

        ids.zones[def.zoneId] = target;
        zoneIds.push_back(def.zoneId);

        // **배정이 계산대로 되는지 기동 때 한 번 찍는다.** 레인 수만 로그에 남기면
        // "3개를 만들었다"까지만 알고 "존마다 다른 레인으로 갔는가"는 모른다 -- TICK 은
        // 그게 깨지는 순간 두 존의 틱이 한 스레드로 합쳐지는데 증상이 "좀 느리다"뿐이라
        // 눈으로 못 찾는다.
        const auto tickLanes = TickLaneCount(zoneCount);
        LOG.Info(ELogCategory::General, "레인 배정")
            .KV("Zone", def.zoneId)
            .KV("TickOwner", target.tickOwner.value)
            .KV("TickLane", Core::LaneIndexOf(target.tickOwner, tickLanes, false))
            .KV("BroadcastOwner", target.broadcastOwner.value)
            .KV("BroadcastLane",
                Core::LaneIndexOf(target.broadcastOwner, _config.broadcastThreadCount, true));

        _zones.push_back(std::move(runtime));
    }

    auto timerOwned = std::make_unique<TimerProcessor>(std::move(zoneIds), _config.tickInterval,
                                                      _config.fanoutFlushInterval);
    _timerProcessor = timerOwned.get();
    ids.timer = timerProducer->AddProcessor(std::move(timerOwned));
}

void ZoneApp::Run()
{
    // 패킷 표를 먼저 채운다. 비어 있으면 모든 클라 패킷이 미등록으로 버려진다.
    PlayerStreamHandler::Init();

    // 부하 지표는 레인·연결보다 먼저 켠다(할당 계수기가 몬스터 배치부터 세고, 레인은 시작할 때 켜짐 표시를 읽는다).
    const bool perfEnabled = _config.perfInterval > std::chrono::milliseconds::zero();
    Core::EnablePerfMetrics(perfEnabled, _config.countAllocs);

    InitProducers();
    Core::ProducerHolder::Instance().Start();

    // **담당 존마다 연결을 따로 연다.** 어느 소켓으로 들어왔느냐가 곧 어느 존의 것이냐라,
    // 받는 쪽이 존을 찾는 표를 들 필요가 없다.
    for (auto& runtime : _zones)
    {
        _network.AddConnector(_config.worldHost, _config.worldPort, *runtime.handler,
                              Core::PacketLimits{.maxReceiveBody = _config.maxBodyBytes, .maxSendBody = _config.maxBodyBytes});
    }
    _network.Start();

    // **레인이 돌기 시작한 뒤에 건다** -- 타이머가 만기를 TIMER 레인에 넣기 때문이다.
    _timerProcessor->Start();

    // 레인 적체와 송신 적체를 나란히 남긴다. **부하에서 "어디가 밀렸나"를 판정할 유일한
    // 수단**이라 켜 둔다 -- 처리량 수치만 보면 느리다는 것까지만 알 수 있다.
    // 설정의 0 은 "끈다"이므로 타이머를 아예 만들지 않는다(RepeatingTimer 는 0 주기를 거절한다).
    //
    // 부하 지표(intervals.perf_ms)를 켜면 10초 통계 대신 그것만 띄운다 -- 둘이 같은 히스토그램·송신 최고치를 비우며 읽어 서로 구간을 빼앗는다.
    // 지표는 자기 스레드("Perf")에서 돌고 회차마다 실제 경과 시간을 넘긴다(Core::PerfReporter).
    if (perfEnabled)
    {
        _perfReporter = std::make_unique<Core::PerfReporter>();
        _perfReporter->Start(_config.perfInterval,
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
        });
    }
    else if (_config.statsDumpInterval > std::chrono::milliseconds::zero())
    {
        _statsTimer = std::make_unique<Core::RepeatingTimer>();
        _statsTimer->Start(_config.statsDumpInterval, [this]
        {
            Core::ProducerHolder::Instance().LogStats();
            _network.LogStats();
        });
    }

    SetupSignalHandling();
    std::string zoneIdList;
    for (const auto& def : _config.zones)
    {
        if (!zoneIdList.empty())
        {
            zoneIdList += ",";
        }
        zoneIdList += std::to_string(def.zoneId.Value());
    }

    LOG.Info(ELogCategory::General, "ZoneServer 대기 시작")
        .KV("ZoneIds", zoneIdList)
        .KV("IoThreads", _config.ioThreadCount)
        .KV("LbLanes", _config.lbThreadCount)
        .KV("BasicLanes", _config.basicThreadCount)
        .KV("TickLanes", TickLaneCount(_config.zones.size()))
        .KV("BroadcastLanes", _config.broadcastThreadCount)
        .KV("TimerLanes", kTimerLaneCount)
        .KV("WorldHost", _config.worldHost).KV("WorldPort", _config.worldPort)
        .KV("TickMs", _config.tickInterval.count())
        .KV("GhostRoute", _config.ghostRoute == ZoneConfig::EGhostRoute::World ? "world" : "off")
        .KV("KillLootGrant", _config.killLootGrant == EKillLootGrant::All ? "all"
                                 : _config.killLootGrant == EKillLootGrant::Reflect ? "reflect" : "off")
        .KV("SpawnScale", _config.spawnScale)
        .KV("PerfMs", _config.perfInterval.count())
        .KV("MaxMoveStep", _config.limits.maxMoveStep)
        .KV("MaxMailCount", _config.limits.maxMailCount)
        .KV("MaxItemStack", _config.limits.maxItemStack)
        .KV("MailDurationSec", std::format("{}~{}", _config.limits.mailDurationMinSec, _config.limits.mailDurationMaxSec));

    {
        std::unique_lock lock(_stopMutex);
        _stopCondition.wait(lock, [this] { return _stopRequested; });
    }

    // **네트워크는 맨 나중에 멈춘다.** 레인이 마저 처리하며 만든 UnitOfWork 스트림과 결과가 World 로
    // 나가야 하므로, I/O 를 먼저 세우면 그 전송이 세션 송신 큐에 쌓인 채 사라진다.
    //
    // **일을 주는 쪽부터 끊는다.** 타이머가 살아 있으면 이미 닫히는 레인에 만기가 들어간다.
    if (_perfReporter)
    {
        _perfReporter->Stop();
    }
    if (_statsTimer)
    {
        _statsTimer->Stop();
    }
    if (_timerProcessor != nullptr)
    {
        _timerProcessor->Stop();
    }

    Core::ProducerHolder::Instance().Stop();

    // 레인이 비운 결과가 소켓으로 다 나갈 때까지 잠시 기다린다(상한 2초 -- 상대가 받지 않으면 끝이 없다).
    const auto flushDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (Core::SendStats::Instance().PendingFrames() > 0 && std::chrono::steady_clock::now() < flushDeadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    _network.Stop();
    _network.Join();

    LOG.Info(ELogCategory::General, "ZoneServer 종료 완료");
}

void ZoneApp::Stop()
{
    // 여기서 네트워크를 멈추지 않는다. Run() 을 깨워 순서대로 내려가게 한다.
    {
        const std::lock_guard lock(_stopMutex);
        _stopRequested = true;
    }
    _stopCondition.notify_one();
}

void ZoneApp::SetupSignalHandling()
{
    // 콜백은 OS 가 만든 스레드에서 돈다. Stop() 은 다른 스레드에서 불러도 되는 함수다.
    _shutdownSignal.Install([this](const std::string_view signalName)
    {
        LOG.Info(ELogCategory::General, "시그널 수신, 종료 절차 시작").KV("Signal", signalName);
        Stop();
    });
}
