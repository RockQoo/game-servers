#pragma once

#include "Server/Core/Src/Network/Connector.h"
#include "Server/Core/Src/Network/IoWorkerPool.h"
#include "Server/Core/Src/Network/Listener.h"
#include "Server/Core/Src/Network/SessionTracker.h"
#include "Server/Core/Src/Network/TrafficStats.h"

namespace Core
{
    class IPacketHandler;

    // 프로세스의 소켓 계층 전부(I/O 워커 + accept·connect). 프레임 조립까지 하고 그다음이 파이프라인 레인이다.
    // App 이 Listener 를 직접 들지 않는 이유: 포트마다 Run/Stop 두 곳을 고쳐야 해 하나를 빠뜨려도 컴파일되고
    // "종료 때 그 포트만 안 닫히는" 실수가 난다.
    // 호출 순서: AddListener/AddConnector 다 → Start() → Join(). Stop() 은 다른 스레드(시그널 핸들러)에서 불린다.
    class Service final
    {
    public:
        using UPtr = std::unique_ptr<Service>;

        explicit Service(const size_t ioThreadCount);
        ~Service();

        Service(const Service&) = delete;
        Service& operator=(const Service&) = delete;

        // Start() 전에만 부른다. 여기서 포트를 잡아 이미 쓰는 포트·잘못된 주소면 이 자리에서 예외(기동 실패).
        // Core 는 상대를 모르므로 공개·내부 포트마다 다른 limits·keepAlive({} = 끔)는 부르는 쪽이 정한다.
        // keepAlive 에 기본 인자를 두지 않는다: 빠뜨리면 조용히 꺼지지 않고 컴파일 오류가 나게(TcpKeepAliveTest).
        void AddListener(const std::string& bindAddress, const uint16_t port, IPacketHandler& handler,
                         const PacketLimits limits, const TcpKeepAlive keepAlive);

        // 상대가 아직 안 떠 있어도 되고 붙을 때까지 재시도한다.
        void AddConnector(std::string host, const uint16_t port, IPacketHandler& handler, const PacketLimits limits);

        // Start() 뒤에 연결을 그때그때 여는 쪽(BotServer 처럼 접속 하나 = 봇 하나)이 쓴다. 어느 스레드에서 불러도 된다.
        // Start 전이나 Stop 뒤면 std::logic_error. 붙을 때까지 재시도하며 그만두려면 돌려받은 것을 Stop 한다. handler
        // 는 그 연결이 닫힐 때(OnClosed)까지 살아 있어야 한다. 전제: 세션 id 는 Connector 마다 1부터라 연결끼리 겹친다
        // -- 연결을 가리는 것은 handler 다.
        Connector::SPtr Connect(std::string host, const uint16_t port, IPacketHandler& handler,
                                const PacketLimits limits);

        void Start();

        // Stop() 이 불려야 끝난다.
        void Join();

        // 여러 번 불려도 안전하다. 닫힌 세션마다 OnClosed 가 I/O 스레드에서 한 번씩 불린다.
        void Stop();

        // 최고치를 비우며 읽으므로 덤프 주기마다 한 번만, LogPerf 와 같이 돌리지 않는다.
        void LogStats() const;

        // 지표 스레드 하나에서만 부른다. SendStats 를 비우며 읽으므로 LogStats 와 같이 돌리지 않는다.
        void LogPerf();

    private:
        TrafficStats::Totals _lastTraffic{TrafficStats::Instance().Read()};

        // 맨 앞에 둔다: Listener/Connector 가 참조로 들어 그들보다 늦게 해제돼야 한다.
        SessionTracker _sessionTracker;

        IoWorkerPool _ioPool;

        std::vector<Listener::SPtr> _listeners;
        // Connect 가 Start 뒤 다른 스레드에서 더하므로 잠근다.
        std::mutex _connectorsMutex;
        std::vector<Connector::SPtr> _connectors;
        bool _isStarted{false};
        // Stop 이 목록을 복사한 뒤 더한 연결은 Stop 을 못 받는다. 그래서 Stop 뒤 Connect 는 던진다.
        bool _isStopped{false};
    };
}
