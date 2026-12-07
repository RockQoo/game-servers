#pragma once

#include "Server/Core/Src/Network/Connector.h"
#include "Server/Core/Src/Network/IoWorkerPool.h"
#include "Server/Core/Src/Network/Listener.h"
#include "Server/Core/Src/Network/SessionTracker.h"
#include "Server/Core/Src/Network/TrafficStats.h"

namespace Core
{
    class IPacketHandler;

    // **이 프로세스의 소켓 계층 전부.** I/O 워커(완료 포트 + 스레드)와 그 위에서 도는 accept·connect 를
    // 한 덩어리로 소유한다. 여기서 완료를 받아 프레임까지 조립하고, 그다음부터가 파이프라인 레인이다.
    //
    // **왜 App 이 Listener 를 직접 들지 않는가**: 포트가 늘 때마다 App 에 멤버가 하나씩 늘고,
    // 그때마다 Run()/Stop() 두 곳을 같이 고쳐야 했다. 하나를 빠뜨려도 컴파일은 되므로
    // "종료 때 그 포트만 안 닫히는" 종류의 실수가 난다. 목록으로 들고 있으면 그 실수가 없다.
    //
    // **호출 순서**: AddListener/AddConnector 를 다 부른 뒤 Start() -> Join().
    // Stop() 은 시그널 핸들러처럼 **다른 스레드에서** 불린다.
    class Service final
    {
    public:
        explicit Service(const size_t ioThreadCount);
        ~Service();

        Service(const Service&) = delete;
        Service& operator=(const Service&) = delete;

        // **Start() 전에만 부른다.** 여기서 포트를 잡으므로, 이미 쓰는 포트나 잘못된 주소면 이
        // 자리에서 예외가 난다(기동 실패가 드러나는 지점이다). bindAddress 는 "0.0.0.0"(모든
        // 인터페이스) 또는 특정 주소다 -- 서버끼리만 쓰는 포트를 모든 인터페이스에 열지 않는다.
        //
        // limits 는 이 포트로 받은 세션 전부의 받기·보내기 본문 상한이다(PacketLimits). Core 는 상대가 누구인지 모르므로
        // 공개 포트(클라이언트)와 내부 포트(서버)에 다른 값을 주는 것은 부르는 쪽(서버 앱 설정)이 한다.
        //
        // keepAlive 는 이 포트로 받은 소켓마다 거는 TCP keepalive 다(빈 값 {} 이면 끔). 공개 포트(클라이언트)만 켜는 것도 부르는 쪽이 정한다.
        // 기본 인자를 두지 않는다 -- 중간에 빠뜨리면 조용히 꺼지지 않고 컴파일 오류가 난다(배선 테스트 TcpKeepAliveTest).
        void AddListener(const std::string& bindAddress, const uint16_t port, IPacketHandler& handler,
                         const PacketLimits limits, const TcpKeepAlive keepAlive);

        // 바깥으로 나가는 링크. 상대가 아직 안 떠 있어도 되고, 붙을 때까지 재시도한다. limits 는 AddListener 와 같다.
        void AddConnector(std::string host, const uint16_t port, IPacketHandler& handler, const PacketLimits limits);

        // I/O 스레드를 띄우고 등록된 것을 전부 시작한다. **블로킹하지 않는다.**
        void Start();

        // I/O 스레드가 끝날 때까지 기다린다. Stop() 이 불려야 끝난다.
        void Join();

        // accept/connect 를 끊고, 살아 있는 세션을 모두 닫은 뒤 I/O 스레드를 세운다. 여러 번 불려도 안전하다.
        // 닫힌 세션마다 IPacketHandler::OnClosed 가 I/O 스레드에서 한 번씩 불린다.
        void Stop();

        // 송신 큐 적체를 로그로 남긴다. **레인 적체와 나란히 봐야 뜻이 선다** --
        // 레인이 한가한데 여기가 밀려 있으면 목이 소켓이라는 뜻이다.
        // 최고치는 읽으면서 리셋되므로 덤프 주기마다 한 번만 부른다.
        void LogStats() const;

        // 부하 측정용 지표 한 줄(intervals.perf_ms, 기본 꺼짐): 송신 적체(SendStats -- 최고치를 비우며 읽으므로 LogStats 와 같이
        // 돌리지 않는다)와 지난번 부른 뒤로 흘러간 양(TrafficStats 차이). 프로세스 전체 합이다. 지표 타이머 하나에서만 부른다.
        void LogPerf();

    private:
        // LogPerf 가 차이를 내려고 들고 있는 앞 누적값.
        TrafficStats::Totals _lastTraffic{TrafficStats::Instance().Read()};

        // 맨 앞에 둔다: Listener/Connector 가 참조로 들고 있으므로 그들보다 늦게 해제돼야 한다.
        SessionTracker _sessionTracker;

        IoWorkerPool _ioPool;

        // 둘 다 enable_shared_from_this 라 shared_ptr 로만 소유된다(비동기 완료 핸들러가
        // 도는 동안 자기 생존을 보장해야 한다).
        std::vector<std::shared_ptr<Listener>> _listeners;
        std::vector<std::shared_ptr<Connector>> _connectors;
    };
}
