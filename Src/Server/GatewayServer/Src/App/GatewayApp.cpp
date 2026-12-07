#include "pch.h"
#include "App/GatewayApp.h"
#include "App/GatewayPerf.h"


GatewayApp::GatewayApp(GatewayConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
    , _clientHandler(_sessionManager, _worldLink, _config.loginTimeout)
    , _worldLinkHandler(_sessionManager, _worldLink)
{
}

void GatewayApp::Run()
{
    // 부하 지표는 연결을 받기 전에 켠다(할당 계수기가 첫 세션부터 센다).
    const bool perfEnabled = _config.perfInterval > std::chrono::milliseconds::zero();
    Core::AllocCounters::Instance().SetEnabled(perfEnabled && _config.countAllocs);
    GatewayPerf::Instance().SetEnabled(perfEnabled);

    // 본문 상한: World 링크는 양방향 packet.max_body_bytes. 클라이언트 포트는 받기만 packet.max_client_body_bytes(클라이언트가 보내는 것),
    // 보내기(서버 -> 클라이언트)는 packet.max_body_bytes 다 -- World 에서 받은 것을 봉투만 벗겨 넘기므로 같은 상한이어야 한다(GatewayConfig.h).
    _network.AddConnector(_config.worldHost, _config.worldPort, _worldLinkHandler, WorldLinkLimits(_config));
    // 클라이언트가 붙는 유일한 공개 포트라 모든 인터페이스에 연다.
    // 클라이언트 소켓에만 TCP keepalive 를 켠다(World 링크는 서버끼리라 링크 끊김을 바로 안다).
    _network.AddListener("0.0.0.0", _config.clientPort, _clientHandler, ClientPortLimits(_config), _config.tcpKeepAlive);
    _network.Start();

    // 접속 직후 첫 패킷 시간 초과 검사 타이머. 끈 설정(client.login_timeout_ms 0)이면 걸지 않는다(nullptr).
    _loginTimeoutTimer = _clientHandler.StartLoginTimeoutTimer(_config.loginCheckInterval);

    // 부하 지표(intervals.perf_ms, 0 이면 타이머를 만들지 않는다). Gateway 는 레인이 없어 프로세스·네트워크·릴레이만 찍는다.
    if (perfEnabled)
    {
        _perfReporter = std::make_unique<Core::PerfReporter>();
        _perfTimer = std::make_unique<Core::RepeatingTimer>();
        _perfTimer->Start(_config.perfInterval, [this]
        {
            _perfReporter->Log();
            _network.LogPerf();
            GatewayPerf::Instance().LogAndReset(_sessionManager.Count());
        });
    }

    SetupSignalHandling();

    LOG.Info(ELogCategory::General, "GatewayServer 대기 시작")
        .KV("ClientPort", _config.clientPort)
        .KV("WorldHost", _config.worldHost).KV("WorldPort", _config.worldPort)
        .KV("MaxClientBodyBytes", _config.maxClientBodyBytes).KV("MaxBodyBytes", _config.maxBodyBytes)
        .KV("LoginTimeoutMs", _config.loginTimeout.count())
        .KV("TcpKeepAliveIdleMs", _config.tcpKeepAlive.idle.count())
        .KV("TcpKeepAliveIntervalMs", _config.tcpKeepAlive.interval.count())
        .KV("PerfMs", _config.perfInterval.count());

    _network.Join();

    if (_loginTimeoutTimer)
    {
        _loginTimeoutTimer->Stop();
    }
    if (_perfTimer)
    {
        _perfTimer->Stop();
    }

    LOG.Info(ELogCategory::General, "GatewayServer 종료 완료");
}

void GatewayApp::Stop()
{
    _network.Stop();
}

void GatewayApp::SetupSignalHandling()
{
    // 콜백은 OS 가 만든 스레드에서 돈다. Stop() 은 다른 스레드에서 불러도 되는 함수다.
    _shutdownSignal.Install([this](const std::string_view signalName)
    {
        LOG.Info(ELogCategory::General, "시그널 수신, 종료 절차 시작").KV("Signal", signalName);
        Stop();
    });
}
