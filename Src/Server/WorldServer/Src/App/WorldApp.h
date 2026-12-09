#pragma once

#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Db/DbConnectionPool.h"
#include "Bot/BotRegistry.h"
#include "Bot/ClassSkills.h"
#include "Handler/B2WHandler.h"
#include "Handler/G2WHandler.h"
#include "Handler/Z2WHandler.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"
#include "World/ZoneRegistry.h"

#include "App/WorldConfig.h"

// 프로세서 객체는 여기가 소유하지 않는다: AddProcessor 에 넘기고 돌려받은 id 만 Ids() 에 둔다.
class WorldApp
{
public:
    explicit WorldApp(WorldConfig config);
    ~WorldApp();

    void Run();
    void Stop();

private:
    void InitProducers();
    void SetupSignalHandling();

    WorldConfig _config;

    // io 스레드는 파이프라인 레인과 별개의 스레드 벌이다(스레드 수를 셀 때 따로 센다).
    Core::Service _network;

    // 여러 처리기가 같이 보므로 App 이 소유한다. 잠금은 표(맵)만 지키고, 꺼낸 PlayerInfo 내용은 레인 어피니티가 지킨다.
    PlayerManager::RwLocked _playerManager;
    ZoneRegistry::RwLocked _zoneRegistry;

    // Basic·Login·Timer 가 빌려 쓰므로 레인보다 오래 산다.
    KeepAlivePolicy _keepAlive;

    // 실제 연결은 첫 쿼리에서 열린다: 기동 때 DB 가 없어도 서버는 뜨고 로그인만 LoginDbFailure 로 실패한다.
    Core::DbConnectionPool _dbPool;

    // Basic·Login 이 빌려 쓰므로 레인보다 오래 산다.
    BotRegistry _botRegistry;

    // Basic 이 빌려 쓴다(오프라인 시작 기술 검사). 기동 때 읽고 바꾸지 않는다.
    ClassSkills _classSkills;

    G2WHandler _gatewayLinkHandler;
    B2WHandler _botLinkHandler;
    Z2WHandler _zoneLinkHandler;

    // 소유는 레인이다. Start/Stop 을 부르려고 포인터만 든다.
    class TimerProcessor* _timerProcessor{nullptr};

    // 자기 스레드가 위 멤버를 부르므로 그보다 뒤에 선언해 먼저 멈춘다. 10초 통계 타이머는 지표를 끈 때만 돈다.
    std::unique_ptr<Core::PerfReporter> _perfReporter;
    std::unique_ptr<Core::RepeatingTimer> _statsTimer;

    // 마지막 멤버여야 한다: 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로 콜백이 만지는 위 멤버들이 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
