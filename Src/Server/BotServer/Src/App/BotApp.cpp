#include "pch.h"
#include "App/BotApp.h"

namespace
{
    // 봇 판단 주기 = 서버 존 틱(50ms). 이동을 이 주기로 한 걸음씩 보낸다(클라이언트와 같다).
    constexpr std::chrono::milliseconds kTickInterval{50};
    constexpr std::chrono::milliseconds kWorldRetryInterval{1000};
}

BotApp::BotApp(BotConfig config, BotGameData data)
    : _config(std::move(config))
    , _data(std::move(data))
    , _network(_config.ioThreadCount)
    , _manager(_config, _data, _worldLinkHandler, [this](Core::IPacketHandler& handler)
    {
        return _network.Connect(_config.gatewayHost, _config.gatewayPort, handler, ClientLinkLimits());
    })
{
}

void BotApp::Run()
{
    _network.Start();
    _worldConnector = _network.Connect(_config.worldHost, _config.worldPort, _worldLinkHandler, WorldLinkLimits());
    _tickTimer.Start(kTickInterval, [this] { OnTick(); });

    _shutdownSignal.Install([this](const std::string_view signalName)
    {
        LOG.Info(ELogCategory::General, "시그널 수신, 종료 절차 시작").KV("Signal", signalName);
        Stop();
    });

    LOG.Info(ELogCategory::General, "BotServer 시작")
        .KV("GatewayHost", _config.gatewayHost).KV("GatewayPort", _config.gatewayPort)
        .KV("WorldHost", _config.worldHost).KV("WorldPort", _config.worldPort)
        .KV("MaxOfflineBots", _config.maxOfflineBots)
        .KV("DevBots", _config.devBots.count).KV("DevBotPrefix", _config.devBots.prefix);

    _network.Join();

    _tickTimer.Stop();
    _manager.Shutdown();
    LOG.Info(ELogCategory::General, "BotServer 종료 완료");
}

void BotApp::Stop()
{
    _network.Stop();
}

void BotApp::OnTick()
{
    const auto now = std::chrono::steady_clock::now();
    if (_worldConnector->IsFinished() && !_worldLinkHandler.HasLink() && now >= _worldRetryAt)
    {
        _worldRetryAt = now + kWorldRetryInterval;
        try
        {
            _worldConnector = _network.Connect(_config.worldHost, _config.worldPort, _worldLinkHandler, WorldLinkLimits());
        }
        catch (const std::exception& ex)
        {
            // 종료 중(Service 가 멈췄다)이면 던진다. 다음 틱에 Join 이 돌아온다.
            LOG.Warning(ELogCategory::General, "World 다시 연결 실패").KV("Message", ex.what());
        }
    }
    _manager.Tick(now);
}
