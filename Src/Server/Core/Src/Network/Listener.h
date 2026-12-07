#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/IoOperation.h"
#include "Server/Core/Src/Network/TcpKeepAlive.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

namespace Core
{
    class IPacketHandler;
    class IoWorker;
    class IoWorkerPool;
    class SessionTracker;

    // 들어오는 TCP 연결을 계속 받는 루프(AcceptEx). 새로 생기는 Session마다 풀에서 라운드로빈으로
    // 고른 워커를 붙여주므로, 접속이 많아져도 여러 I/O 스레드로 고르게 퍼진다.
    //
    // **어느 주소에 열지는 부르는 쪽이 정한다.** 클라이언트가 붙는 포트는 모든 인터페이스
    // ("0.0.0.0"), 서버끼리만 쓰는 포트는 루프백이나 내부망 주소다. IPv4 주소만 받는다. 잘못된 주소
    // 문자열이거나 이미 쓰는 포트면 생성자에서 예외가 난다(기동 실패로 드러난다).
    //
    // **AcceptEx 를 한 번에 하나만 건다.** 받자마자 다음 것을 걸므로 서버끼리의 링크와 이 프로젝트의
    // 접속 규모에는 충분하다. 접속이 한꺼번에 몰리는 공개 포트라면 여러 개를 미리 걸어 두는 것이 정석이다.
    class Listener final : public std::enable_shared_from_this<Listener>
    {
    public:
        // limits 는 이 포트로 받은 세션 전부의 본문 상한이다(PacketLimits). keepAlive 는 받은 소켓마다 거는 TCP keepalive(빈 값 {} 이면 끔, 기본 인자 없음 -- Service::AddListener 주석).
        Listener(IoWorker& acceptWorker, IoWorkerPool& sessionWorkers, const std::string& bindAddress,
                 const uint16_t port, IPacketHandler& handler, const PacketLimits limits, SessionTracker& tracker,
                 const TcpKeepAlive keepAlive);
        ~Listener();

        Listener(const Listener&) = delete;
        Listener& operator=(const Listener&) = delete;

        void Start();

        // 다른 스레드(종료 경로)에서 불린다. 여러 번 불려도 안전하다.
        void Stop();

    private:
        struct AcceptOperation final : IoOperation
        {
            explicit AcceptOperation(Listener& owner) : listener(owner) {}

            void Complete(DWORD /*bytesTransferred*/, const DWORD error) override
            {
                const std::shared_ptr<Listener> self = std::move(keepAlive);
                listener.OnAccept(error);
            }

            void Discard() override;

            Listener& listener;
            std::shared_ptr<Listener> keepAlive;

            // 미리 만들어 AcceptEx 에 넘기는 소켓. 연결이 들어오면 이 소켓이 그 연결이 된다.
            SOCKET acceptSocket{INVALID_SOCKET};

            // AcceptEx 가 로컬·원격 주소를 써 넣는 자리. 주소마다 "주소 크기 + 16" 이 필요하다(문서 규칙).
            static constexpr DWORD kAddressLength = sizeof(sockaddr_in) + 16;
            std::array<char, kAddressLength * 2> addressBuffer{};
        };

        void DoAccept();
        void OnAccept(DWORD error);
        void ScheduleRetry();

        IoWorker& _acceptWorker;
        IoWorkerPool& _sessionWorkers;
        IPacketHandler& _handler;
        const PacketLimits _limits;
        SessionTracker& _tracker;
        const TcpKeepAlive _keepAlive;

        // Stop() 이 다른 스레드에서 닫으므로 원자적으로 바꾼다. 닫으면 INVALID_SOCKET.
        std::atomic<SOCKET> _listenSocket{INVALID_SOCKET};
        std::atomic<bool> _stopped{false};
        std::atomic<SessionId> _nextSessionId{1};

        AcceptOperation _acceptOperation{*this};

        // accept 가 실패했을 때 바로 다시 걸지 않고 잠시 쉬는 데 쓴다(소켓 고갈 같은 지속 오류에서
        // 바쁜 루프와 오류 로그 폭주를 막는다).
        ThreadpoolTimer _retryTimer{[this] { DoAccept(); }};
    };
}
