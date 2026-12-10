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

    _manager.Shutdown();
    LOG.Info(ELogCategory::General, "BotServer 종료 완료");
    // 창 닫기 처리기가 이 표시를 기다렸다가 돌아가면 OS 가 바로 프로세스를 끝내므로 로그를 먼저 비운다.
    Core::Logger::Instance().Flush();
    _shutdownSignal.MarkFinished();
}

void BotApp::Stop()
{
    // 틱부터 세운다: 틱이 여는 연결(World 다시 연결·개발 봇)은 Service 가 멈춘 뒤면 Connect 가 던진다.
    _tickTimer.Stop();
    _network.Stop();
}

// 예외: 다른 서버는 타이머가 박자만 알리고 일은 레인이 하지만, BotServer 는 일할 스레드가 틱 하나뿐이라 타이머 콜백에서 바로 돈다.
// 레인으로 옮겨도 한 틱 안의 동기 연결 시작(Connect)이 다음 틱을 미는 것은 같다. 콜백은 겹치지 않는다(RepeatingTimer).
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
            // Stop 이 틱을 먼저 세워 종료 중에는 오지 않는다. 오면 다음 틱(1초 뒤)에 다시 해 본다.
            LOG.Warning(ELogCategory::General, "World 다시 연결 실패").KV("Message", ex.what());
        }
    }
    _manager.Tick(now);
}
