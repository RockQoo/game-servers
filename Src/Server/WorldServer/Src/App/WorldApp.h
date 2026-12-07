#pragma once

#include "Server/Core/Src/Console/ShutdownSignal.h"
#include "Server/Core/Src/Network/Service.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Db/DbConnectionPool.h"
#include "Handler/G2WHandler.h"
#include "Handler/Z2WHandler.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"
#include "World/ZoneRegistry.h"

#include "App/WorldConfig.h"

// 전체를 조립하는 곳: Gateway용/Zone용 accept 포트 둘, 클라이언트/Zone 라우팅 테이블,
// 그리고 이 프로세스의 레인 전부.
//
// **프로세서 객체는 여기가 소유하지 않는다.** InitProducers()에서 make_unique로 만들어
// MessageProducer::AddProcessor에 넘기고, 돌려받은 ProcessorId만 Ids()에 보관한다 --
// 보내는 쪽은 그 id만 알면 되고 객체를 몰라도 된다.
class WorldApp
{
public:
    explicit WorldApp(WorldConfig config);
    ~WorldApp();

    void Run();
    void Stop();

private:
    // 레인을 만들고 프로세서를 등록한다. **World의 레인 구성은 이 함수가 전부다.**
    void InitProducers();
    void SetupSignalHandling();

    WorldConfig _config;

    // **소켓 단계 전부** -- io 스레드와 accept 포트 셋을 여기가 들고 있다. IOCP 완료와 프레임
    // 조립을 맡고, 파이프라인 레인(MessageProducer)과는 별개의 스레드 벌이다(스레드 수를 셀 때
    // 따로 세어야 한다).
    Core::Service _network;

    // 두 표 다 App 이 소유하고 처리기·I/O 핸들러가 참조로 빌려 쓴다. **어느 한 처리기의
    // 것이라고 할 수 없다** -- PlayerManager 만 해도 I/O 핸들러(주인 뽑기) · Basic(라우팅) ·
    // Login(인증)이 모두 본다.
    //
    // RwLocked 인 이유는 표 자체(맵)를 여러 스레드가 동시에 여닫기 때문이다. 표에서 꺼낸
    // PlayerInfo 의 내용은 락이 아니라 어피니티가 보호한다(그쪽 클래스 주석).
    PlayerManager::RwLocked _playerManager;
    ZoneRegistry::RwLocked _zoneRegistry;

    // 무패킷 시간 초과 판정(world.cfg keepalive.*). Basic(시각 갱신·끊기 지시)·Login(로그인 결말에서 시각 갱신)·Timer(훑기)가 빌려 쓴다 -- 레인보다 오래 산다.
    KeepAlivePolicy _keepAlive;

    // 커넥션은 DB 레인 스레드마다 thread_local로 하나씩 만들어진다. 그래서 여기서 만드는
    // 것은 "연결 문자열을 든 팩토리" 하나뿐이고, 실제 연결은 첫 쿼리에서 열린다 --
    // 기동 시점에 DB가 안 떠 있어도 서버는 뜨고, 로그인만 LoginDbFailure로 실패한다.
    Core::DbConnectionPool _dbPool;

    // 포트마다 하나. 소켓 스레드에서 돌며 바이트를 레인으로 넘기기만 한다.
    G2WHandler _gatewayLinkHandler;
    Z2WHandler _zoneLinkHandler;

    // TIMER 레인의 주기 작업을 거는 쪽. 프로세서 객체 자체는 레인이 소유하고, 여기서는
    // Start/Stop을 부르려고 포인터만 들고 있다.
    class TimerProcessor* _timerProcessor{nullptr};

    // 부하 지표(intervals.perf_ms 를 켰을 때만). 자기 스레드("Perf")가 위 멤버를 부르므로 그보다 뒤에 선언해 먼저 멈춘다(소멸자가 스레드를 기다린다).
    // 아래 10초 통계 타이머는 지표를 끈 때만 돈다.
    std::unique_ptr<Core::PerfReporter> _perfReporter;
    std::unique_ptr<Core::RepeatingTimer> _statsTimer;

    // **마지막 멤버다.** 가장 먼저 소멸하며 도는 Ctrl+C 콜백을 기다리므로, 콜백이 만지는 위 멤버들이
    // 그동안 살아 있다.
    Core::ShutdownSignal _shutdownSignal;
};
