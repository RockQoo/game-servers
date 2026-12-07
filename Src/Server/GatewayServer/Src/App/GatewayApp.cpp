#include "pch.h"
#include "App/GatewayApp.h"


GatewayApp::GatewayApp(GatewayConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
    , _clientHandler(_sessionManager, _worldLink, _config.loginTimeout)
    , _worldLinkHandler(_sessionManager, _worldLink)
{
}

void GatewayApp::Run()
{
    // 본문 상한: World 링크는 양방향 packet.max_body_bytes. 클라이언트 포트는 받기만 packet.max_client_body_bytes(클라이언트가 보내는 것),
    // 보내기(서버 -> 클라이언트)는 packet.max_body_bytes 다 -- World 에서 받은 것을 봉투만 벗겨 넘기므로 같은 상한이어야 한다(GatewayConfig.h).
    _network.AddConnector(_config.worldHost, _config.worldPort, _worldLinkHandler, WorldLinkLimits(_config));
    // 클라이언트가 붙는 유일한 공개 포트라 모든 인터페이스에 연다.
    // 클라이언트 소켓에만 TCP keepalive 를 켠다(World 링크는 서버끼리라 링크 끊김을 바로 안다).
    _network.AddListener("0.0.0.0", _config.clientPort, _clientHandler, ClientPortLimits(_config), _config.tcpKeepAlive);
    _network.Start();

    // 접속 직후 첫 패킷 시간 초과. 콜백은 스레드풀 스레드에서 표를 훑고 Close 만 부른다(닫기는 세션의 I/O 워커가 한다).
    if (_config.loginTimeout > std::chrono::milliseconds::zero())
    {
        _loginTimeoutTimer = std::make_unique<Core::RepeatingTimer>();
        _loginTimeoutTimer->Start(_config.loginCheckInterval, [this] { static_cast<void>(_clientHandler.CloseLoginTimeouts()); });
    }

    SetupSignalHandling();

    LOG.Info(ELogCategory::General, "GatewayServer 대기 시작")
        .KV("ClientPort", _config.clientPort)
        .KV("WorldHost", _config.worldHost).KV("WorldPort", _config.worldPort)
        .KV("MaxClientBodyBytes", _config.maxClientBodyBytes).KV("MaxBodyBytes", _config.maxBodyBytes)
        .KV("LoginTimeoutMs", _config.loginTimeout.count())
        .KV("TcpKeepAliveIdleMs", _config.tcpKeepAlive.idle.count())
        .KV("TcpKeepAliveIntervalMs", _config.tcpKeepAlive.interval.count());

    _network.Join();

    if (_loginTimeoutTimer)
    {
        _loginTimeoutTimer->Stop();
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
