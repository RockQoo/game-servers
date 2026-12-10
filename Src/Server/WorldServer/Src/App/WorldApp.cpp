#include "pch.h"
#include "App/WorldApp.h"
#include "App/WorldPerf.h"

#include "Processor/BasicProcessor.h"
#include "Processor/DbProcessor.h"
#include "Processor/LoginProcessor.h"
#include "Processor/ProcessorIds.h"
#include "Processor/TimerProcessor.h"
#include "Server/Core/Src/Network/Session.h"

namespace
{
    // 하나로 고정한다: 늘리면 같은 주기 작업의 두 만기가 다른 스레드에서 겹쳐 돌 수 있다.
    constexpr int32_t kTimerLaneCount = 1;
}

WorldApp::WorldApp(WorldConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
    , _keepAlive(_config.keepAlive)
    , _dbPool(_config.dbConnectionString)
    , _botRegistry(_config.offlineTicketTtl)
    , _classSkills(ClassSkills::Load(_config.dataDir))
{
}

WorldApp::~WorldApp()
{
    // 레인의 프로세서들이 이 App 의 멤버를 참조하므로 레인을 먼저 버린다.
    Core::ProducerHolder::Instance().Shutdown();
}

// TICK·BROADCAST·LB 가 없다: World 에는 시간·좌표·시야가 없어 박자와 팬아웃이 필요 없고, 수신 1차 파싱은 BASIC 이 겸한다.
void WorldApp::InitProducers()
{
    auto& producerHolder = Core::ProducerHolder::Instance();

    producerHolder.InitProducer(Core::EProducerType::Basic, static_cast<int32_t>(_config.basicThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Db,    static_cast<int32_t>(_config.dbThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Timer, kTimerLaneCount);

    auto& ids = Ids();

    auto* const basicProducer = producerHolder.GetProducer(Core::EProducerType::Basic);

    // BasicProcessor 가 LoginProcessor 를 직접 참조한다: 같은 레인·같은 주인의 한 흐름이라 메시지로 돌리면 홉과 복사만 는다.
    auto loginOwned = std::make_unique<LoginProcessor>(_playerManager, _keepAlive, _botRegistry, _config.login);
    LoginProcessor& login = *loginOwned;
    ids.login = basicProducer->AddProcessor(std::move(loginOwned));

    ids.main = basicProducer->AddProcessor(
        std::make_unique<BasicProcessor>(_playerManager, _zoneRegistry, login, _config.channelCapacity, _keepAlive,
                                         _botRegistry, _classSkills));

    auto* const dbProducer = producerHolder.GetProducer(Core::EProducerType::Db);
    ids.db = dbProducer->AddProcessor(std::make_unique<DbProcessor>(_dbPool, _config.dbMaxAttempts));

    auto* const timerProducer = producerHolder.GetProducer(Core::EProducerType::Timer);
    auto timerOwned = std::make_unique<TimerProcessor>(_playerManager, _keepAlive);
    _timerProcessor = timerOwned.get();
    ids.timer = timerProducer->AddProcessor(std::move(timerOwned));
}

void WorldApp::Run()
{
    // 레인·연결보다 먼저 켠다: 레인은 시작할 때 켜짐 표시를 한 번 읽는다.
    const bool perfEnabled = _config.perfInterval > std::chrono::milliseconds::zero();
    Core::EnablePerfMetrics(perfEnabled, _config.countAllocs);
    WorldPerf::Instance().SetEnabled(perfEnabled);

    InitProducers();
    Core::ProducerHolder::Instance().Start();

    // TCP keepalive 는 끈다: 서버끼리 링크라 끊김을 바로 안다(클라이언트 포트만 Gateway 가 켠다).
    const Core::PacketLimits linkLimits{.maxReceiveBody = _config.maxBodyBytes, .maxSendBody = _config.maxBodyBytes};
    const Core::TcpKeepAlive linkKeepAlive{};
    _network.AddListener(_config.bindAddress, _config.gatewayPort, _gatewayLinkHandler, linkLimits, linkKeepAlive);
    _network.AddListener(_config.bindAddress, _config.zonePort, _zoneLinkHandler, linkLimits, linkKeepAlive);
    _network.AddListener(_config.bindAddress, _config.botPort, _botLinkHandler, linkLimits, linkKeepAlive);
    _network.Start();

    // 레인이 돈 뒤에 건다: 만기를 TIMER 레인에 넣는다.
    _timerProcessor->Start();

    // 10초 통계는 부하에서 어디가 밀렸나를 볼 유일한 수단이라 기본으로 켠다. 지표를 켜면 그것만 띄운다(둘이 같은 히스토그램을 비우며 읽는다).
    // 0 이면 타이머를 만들지 않는다(RepeatingTimer 는 0 주기를 거절한다).
    if (perfEnabled)
    {
        _perfReporter = std::make_unique<Core::PerfReporter>();
        _perfReporter->Start(_config.perfInterval, [this](const std::chrono::nanoseconds elapsed)
        {
            Core::ProducerHolder::Instance().LogPerf(elapsed);
            _network.LogPerf();
            WorldPerf::Instance().LogAndReset();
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

    LOG.Info(ELogCategory::General, "WorldServer 대기 시작")
        .KV("GatewayPort", _config.gatewayPort).KV("ZonePort", _config.zonePort).KV("BotPort", _config.botPort)
        .KV("IoThreads", _config.ioThreadCount)
        .KV("BasicLanes", _config.basicThreadCount)
        .KV("DbLanes", _config.dbThreadCount)
        .KV("TimerLanes", kTimerLaneCount)
        .KV("PerfMs", _config.perfInterval.count());

    _network.Join();

    // 일을 주는 쪽부터 끊는다: 레인 Stop 은 남은 일을 소진하고 끝나므로 주는 쪽이 먼저 서야 마저 처리된다.
    if (_perfReporter)
    {
        _perfReporter->Stop();
    }
    if (_statsTimer)
    {
        _statsTimer->Stop();
    }
    _timerProcessor->Stop();

    // 레인끼리 순서는 EProducerType 선언 순서다: Db 가 Basic 뒤라 밀린 저장을 마저 소진한다.
    Core::ProducerHolder::Instance().Stop();
    LOG.Info(ELogCategory::General, "WorldServer 종료 완료");
    // 창 닫기 처리기가 이 표시를 기다렸다가 돌아가면 OS 가 바로 프로세스를 끝내므로 로그를 먼저 비운다.
    Core::Logger::Instance().Flush();
    _shutdownSignal.MarkFinished();
}

void WorldApp::Stop()
{
    _network.Stop();
}

void WorldApp::SetupSignalHandling()
{
    // 콜백은 OS 가 만든 스레드에서 돈다(Stop() 은 어느 스레드에서 불러도 된다).
    _shutdownSignal.Install([this](const std::string_view signalName)
    {
        LOG.Info(ELogCategory::General, "시그널 수신, 종료 절차 시작").KV("Signal", signalName);
        Stop();
    });
}
