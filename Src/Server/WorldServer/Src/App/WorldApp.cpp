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
    // TIMER 레인의 레인 수. 만기 판정만 하는 레인이라 하나로 고정한다 -- 늘리면 같은 주기
    // 작업의 두 만기가 서로 다른 스레드에서 겹쳐 돌 수 있다.
    constexpr int32_t kTimerLaneCount = 1;
}

WorldApp::WorldApp(WorldConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
    , _keepAlive(_config.keepAlive)
    , _dbPool(_config.dbConnectionString)
{
}

WorldApp::~WorldApp()
{
    // 레인이 소유한 프로세서들이 이 App의 멤버(_playerManager 등)를 참조하므로, 레인을
    // 먼저 버려야 한다. Run()이 정상 종료했다면 이미 Stop()까지 끝난 상태다.
    Core::ProducerHolder::Instance().Shutdown();
}

// ─────────────────────────────────────────────────────────────────────────────
// 이 프로세스의 레인과 그 위에 얹히는 프로세서. **World의 레인 구성은 여기가 전부다.**
//
//   (소켓)   _network -- accept 포트 셋 + IOCP 완료 + 프레임 조립. 파이프라인 레인이 아니다
//   BASIC    Basic / Login
//   DB       Db
//   TIMER    Timer
//
// **TICK·BROADCAST·LB가 없다.** World에는 흐르는 시간도 좌표·시야도 없어서 박자와 팬아웃이
// 필요 없고, 수신 1차 파싱은 BASIC이 겸한다(그 단계가 좁은 목인 것은 BasicProcessor 주석 참고).
// ─────────────────────────────────────────────────────────────────────────────
void WorldApp::InitProducers()
{
    auto& producerHolder = Core::ProducerHolder::Instance();

    producerHolder.InitProducer(Core::EProducerType::Basic, static_cast<int32_t>(_config.basicThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Db,    static_cast<int32_t>(_config.dbThreadCount));
    producerHolder.InitProducer(Core::EProducerType::Timer, kTimerLaneCount);

    // **AddProcessor가 돌려준 id를 보관해야 다른 곳에서 여기로 메시지를 보낼 수 있다.**
    // 프로세서 객체의 소유권은 레인으로 넘어가고, 여기 남는 것은 id뿐이다.
    auto& ids = Ids();

    auto* const basicProducer = producerHolder.GetProducer(Core::EProducerType::Basic);

    // BasicProcessor가 LoginProcessor를 직접 참조하므로 먼저 만들어 참조를 잡아둔 뒤 등록한다
    // -- 둘은 같은 레인, 같은 주인에서 이어지는 한 흐름이라 메시지로 돌리면 홉과 페이로드
    // 복사가 하나씩 늘 뿐이다.
    // (DB는 참조가 필요 없다 -- DbProcessor::Execute가 PushMsg로 보내는 static 함수다.)
    auto loginOwned = std::make_unique<LoginProcessor>(_playerManager, _keepAlive, _config.login);
    LoginProcessor& login = *loginOwned;
    ids.login = basicProducer->AddProcessor(std::move(loginOwned));

    ids.main = basicProducer->AddProcessor(
        std::make_unique<BasicProcessor>(_playerManager, _zoneRegistry, login, _config.channelCapacity, _keepAlive));

    auto* const dbProducer = producerHolder.GetProducer(Core::EProducerType::Db);
    ids.db = dbProducer->AddProcessor(std::make_unique<DbProcessor>(_dbPool, _config.dbMaxAttempts));

    auto* const timerProducer = producerHolder.GetProducer(Core::EProducerType::Timer);
    auto timerOwned = std::make_unique<TimerProcessor>(_playerManager, _keepAlive);
    _timerProcessor = timerOwned.get();
    ids.timer = timerProducer->AddProcessor(std::move(timerOwned));
}

void WorldApp::Run()
{
    // 부하 지표는 레인·연결보다 먼저 켠다(할당 계수기가 처음부터 세고, 레인은 시작할 때 켜짐 표시를 읽는다).
    const bool perfEnabled = _config.perfInterval > std::chrono::milliseconds::zero();
    Core::EnablePerfMetrics(perfEnabled, _config.countAllocs);
    WorldPerf::Instance().SetEnabled(perfEnabled);

    InitProducers();
    Core::ProducerHolder::Instance().Start();

    // 포트마다 상대가 다르다. 둘 다 같은 io 스레드 벌을 쓰고, 붙은 세션은 Service가 나눠 붙인다.
    // 본문 상한은 두 링크 모두 양방향 packet.max_body_bytes(서버끼리라 같은 값).
    // TCP keepalive 는 끈다(서버끼리 링크, 클라이언트 포트만 Gateway 가 켠다 -- Core::TcpKeepAlive 주석).
    const Core::PacketLimits linkLimits{.maxReceiveBody = _config.maxBodyBytes, .maxSendBody = _config.maxBodyBytes};
    const Core::TcpKeepAlive linkKeepAlive{};
    _network.AddListener(_config.bindAddress, _config.gatewayPort, _gatewayLinkHandler, linkLimits, linkKeepAlive);
    _network.AddListener(_config.bindAddress, _config.zonePort, _zoneLinkHandler, linkLimits, linkKeepAlive);
    _network.Start();

    // **레인이 돌기 시작한 뒤에 건다** -- 타이머가 만기를 TIMER 레인에 넣기 때문이다.
    _timerProcessor->Start();

    // 레인 적체와 송신 적체를 나란히 남긴다. **부하에서 "어디가 밀렸나"를 판정할 유일한
    // 수단**이라 켜 둔다 -- 처리량 수치만 보면 느리다는 것까지만 알 수 있다.
    // 설정의 0 은 "끈다"이므로 타이머를 아예 만들지 않는다(RepeatingTimer 는 0 주기를 거절한다).
    //
    // 부하 지표(intervals.perf_ms)를 켜면 10초 통계 대신 그것만 띄운다 -- 둘이 같은 히스토그램·송신 최고치를 비우며 읽는다.
    // 지표는 자기 스레드("Perf")에서 돌고 회차마다 실제 경과 시간을 넘긴다(Core::PerfReporter).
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
        .KV("GatewayPort", _config.gatewayPort).KV("ZonePort", _config.zonePort)
        .KV("IoThreads", _config.ioThreadCount)
        .KV("BasicLanes", _config.basicThreadCount)
        .KV("DbLanes", _config.dbThreadCount)
        .KV("TimerLanes", kTimerLaneCount)
        .KV("PerfMs", _config.perfInterval.count());

    _network.Join();

    // **일을 주는 쪽부터 끊는다.** MessageProducer::Stop()은 남은 일을 소진한 뒤 스레드를
    // 끝내므로, 주는 쪽이 먼저 서야 받는 쪽이 살아 있는 동안 그 일을 마저 처리한다.
    if (_perfReporter)
    {
        _perfReporter->Stop();
    }
    if (_statsTimer)
    {
        _statsTimer->Stop();
    }
    _timerProcessor->Stop();

    // 레인끼리의 순서는 EProducerType 선언 순서 하나로 정해진다(Basic -> Db -> Timer).
    // Db가 뒤에 있어 밀린 저장을 마저 소진한다.
    Core::ProducerHolder::Instance().Stop();
    LOG.Info(ELogCategory::General, "WorldServer 종료 완료");
}

void WorldApp::Stop()
{
    // 포트를 몇 개 열었든 여기는 한 줄이다 -- 포트가 늘어도 이 함수를 같이 고칠 일이 없다.
    _network.Stop();
}

void WorldApp::SetupSignalHandling()
{
    // 콜백은 OS 가 만든 스레드에서 돈다. Stop() 은 다른 스레드에서 불러도 되는 함수다.
    _shutdownSignal.Install([this](const std::string_view signalName)
    {
        LOG.Info(ELogCategory::General, "시그널 수신, 종료 절차 시작").KV("Signal", signalName);
        Stop();
    });
}
