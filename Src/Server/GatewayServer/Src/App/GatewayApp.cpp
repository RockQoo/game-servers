#include "pch.h"
#include "App/GatewayApp.h"


GatewayApp::GatewayApp(GatewayConfig config)
    : _config(std::move(config))
    , _network(_config.ioThreadCount)
    , _clientHandler(_sessionManager, _worldLink)
    , _worldLinkHandler(_sessionManager, _worldLink)
{
}

void GatewayApp::Run()
{
    _network.AddConnector(_config.worldHost, _config.worldPort, _worldLinkHandler);
    // 클라이언트가 붙는 유일한 공개 포트라 모든 인터페이스에 연다.
    _network.AddListener("0.0.0.0", _config.clientPort, _clientHandler);
    _network.Start();

    SetupSignalHandling();

    _keyBinder.Start();

    LOG.Info(ELogCategory::General, "GatewayServer 대기 시작")
        .KV("ClientPort", _config.clientPort)
        .KV("WorldHost", _config.worldHost).KV("WorldPort", _config.worldPort);

    _network.Join();

    _keyBinder.Stop();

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
