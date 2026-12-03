#pragma once

#include "Server/Core/Src/Console/KeyBinder.h"
#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Handler/C2GHandler.h"
#include "Handler/W2GHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

#include "App/GatewayConfig.h"

// 전체를 조립하는 곳: 클라이언트 accept용 Listener 하나 + World로 나가는 Connector 하나.
// 인증/게임 로직이 전혀 없는 순수 릴레이라 GatewayApp/App보다 훨씬 얇다.
class GatewayApp
{
public:
    explicit GatewayApp(GatewayConfig config);

    void Run();
    void Stop();

private:
    void SetupSignalHandling();

    GatewayConfig _config;

    // 클라이언트 accept 포트 하나 + World로 나가는 링크 하나를 같이 들고 있다.
    Core::Service _network;

    Core::SessionManager _sessionManager;
    Core::SessionHolder _worldLink;
    C2GHandler _clientHandler;
    W2GHandler _worldLinkHandler;

    // F키 테스트 하네스. 콜백은 전용 입력 스레드에서 돈다(서버 레인이 아니다).
    Core::KeyBinder _keyBinder;

    // **마지막 멤버다.** 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로, 콜백이 만지는 위 멤버들이
    // 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
