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
    const bool isPerfEnabled = _metrics.Enable(_config.perfInterval, _config.shouldCountAllocs);
    GatewayPerf::Instance().SetEnabled(isPerfEnabled);

    _network.AddConnector(_config.worldHost, _config.worldPort, _worldLinkHandler, WorldLinkLimits(_config));
    // 클라이언트가 붙는 유일한 공개 포트라 모든 인터페이스(0.0.0.0)에 연다.
    // 클라이언트 소켓에만 TCP keepalive 를 켠다(World 링크는 서버끼리라 링크 끊김을 바로 안다).
    _network.AddListener("0.0.0.0", _config.clientPort, _clientHandler, ClientPortLimits(_config),
                         _config.tcpKeepAlive);
    _network.Start();

    _loginTimeoutTimer = _clientHandler.StartLoginTimeoutTimer(_config.loginCheckInterval);

    _metrics.Start([this](const std::chrono::nanoseconds /*elapsed*/)
    {
        _network.LogPerf();
        GatewayPerf::Instance().LogAndReset(_sessionManager.Count());
    });

    // 콜백은 OS 가 만든 스레드에서 돈다(Stop() 은 어느 스레드에서 불러도 된다).
    _shutdownSignal.InstallStop([this] { Stop(); });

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
    _metrics.Stop();

    LOG.Info(ELogCategory::General, "GatewayServer 종료 완료");
    // 창 닫기 처리기가 이 표시를 기다렸다가 돌아가면 OS 가 바로 프로세스를 끝내므로 로그를 먼저 비운다.
    Core::Logger::Instance().Flush();
    _shutdownSignal.MarkFinished();
}

void GatewayApp::Stop()
{
    _network.Stop();
}
