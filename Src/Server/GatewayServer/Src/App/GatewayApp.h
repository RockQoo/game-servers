#pragma once

#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Handler/C2GHandler.h"
#include "Handler/W2GHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

#include "App/GatewayConfig.h"

// 클라이언트 Listener 하나 + World Connector 하나. 인증·게임 로직이 없는 순수 릴레이다.
class GatewayApp
{
public:
    explicit GatewayApp(GatewayConfig config);

    void Run();
    void Stop();

private:
    void SetupSignalHandling();

    GatewayConfig _config;

    Core::Service _network;

    Core::SessionManager _sessionManager;
    Core::SessionHolder _worldLink;
    C2GHandler _clientHandler;
    W2GHandler _worldLinkHandler;

    // 위 핸들러를 부르므로 그보다 뒤에 선언해 먼저 소멸(타이머 멈춤)한다. 끈 설정이면 비어 있다.
    std::unique_ptr<Core::RepeatingTimer> _loginTimeoutTimer;

    // 자기 스레드가 위 멤버를 부르므로 그보다 뒤에 선언해 먼저 멈춘다.
    std::unique_ptr<Core::PerfReporter> _perfReporter;

    // 마지막 멤버여야 한다: 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로 콜백이 만지는 위 멤버들이 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
