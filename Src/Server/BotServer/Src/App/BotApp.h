#pragma once

#include "App/BotConfig.h"
#include "Bot/BotManager.h"
#include "Data/BotGameData.h"
#include "Handler/W2BHandler.h"
#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

// World 링크 하나 + 봇마다 Gateway 접속 하나. 게임 판단은 틱 스레드(50ms) 하나에서 한다. 자세히: Docs/offline-mode.html
class BotApp
{
public:
    BotApp(BotConfig config, BotGameData data);

    void Run();
    void Stop();

private:
    void OnTick();

    BotConfig _config;
    BotGameData _data;

    Core::Service _network;

    // World 가 나중에 뜨거나 다시 뜨면 다시 붙는다(Service 의 Connector 는 맺은 뒤 끊긴 연결을 다시 잇지 않는다).
    W2BHandler _worldLinkHandler;
    std::shared_ptr<Core::Connector> _worldConnector;
    std::chrono::steady_clock::time_point _worldRetryAt{};

    BotManager _manager;

    // 위 멤버를 부르므로 그보다 뒤에 선언해 먼저 멈춘다.
    Core::RepeatingTimer _tickTimer;

    // 마지막 멤버여야 한다: 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로 콜백이 만지는 위 멤버들이 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
