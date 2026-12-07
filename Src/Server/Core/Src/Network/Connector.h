#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/IoOperation.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Src/Timer/ThreadpoolTimer.h"

namespace Core
{
    class IPacketHandler;
    class IoWorker;
    class SessionTracker;

    // 아웃바운드 TCP 연결(다른 서버에 "클라이언트"로 접속, ConnectEx). Listener와 대칭 구조지만
    // accept 대신 connect라는 점만 다르다 -- 성공하면 똑같이 Session을 만들어
    // IPacketHandler::OnSessionOpened를 호출한다. accept와 connect 둘 다 "세션이 막 시작됐다"는
    // 의미는 동일해서 인터페이스에 별도 OnConnected를 추가하지 않고 재사용했다. **최초 연결에
    // 실패하는 동안만** 재시도 타이머로 계속 시도한다 -- Zone/Gateway가 World보다 먼저 뜨는
    // 기동 순서를 신경 쓰지 않아도 되게 하기 위함이다. 한 번 맺어진 연결이 나중에 끊기는 경우의
    // 재연결은 구현하지 않았다(README "알고 있는 한계" 참고).
    class Connector final : public std::enable_shared_from_this<Connector>
    {
    public:
        // limits 는 이 링크로 맺은 세션의 본문 상한이다(PacketLimits).
        Connector(IoWorker& worker, std::string host, const uint16_t port, IPacketHandler& handler,
                  const PacketLimits limits, SessionTracker& tracker);
        ~Connector();

        Connector(const Connector&) = delete;
        Connector& operator=(const Connector&) = delete;

        void Start();

        // 다른 스레드(종료 경로)에서 불린다. 여러 번 불려도 안전하다.
        void Stop();

    private:
        struct ConnectOperation final : IoOperation
        {
            explicit ConnectOperation(Connector& owner) : connector(owner) {}

            void Complete(DWORD /*bytesTransferred*/, const DWORD error) override
            {
                const std::shared_ptr<Connector> self = std::move(keepAlive);
                connector.OnConnect(error);
            }

            void Discard() override;

            Connector& connector;
            std::shared_ptr<Connector> keepAlive;
        };

        // 주소를 풀고 ConnectEx 를 건다. Start() 를 부른 스레드나 재시도 타이머 스레드에서 돈다.
        void DoConnect();
        void OnConnect(DWORD error);
        void ScheduleRetry();

        IoWorker& _worker;
        std::string _host;
        uint16_t _port;
        IPacketHandler& _handler;
        const PacketLimits _limits;
        SessionTracker& _tracker;

        // 연결을 시도 중인 소켓. Stop() 과 완료 처리 중 **먼저 꺼낸 쪽이 닫는다**(exchange).
        std::atomic<SOCKET> _connectSocket{INVALID_SOCKET};
        std::atomic<bool> _stopped{false};
        std::atomic<SessionId> _nextSessionId{1};

        ConnectOperation _connectOperation{*this};
        ThreadpoolTimer _retryTimer{[this] { DoConnect(); }};

        static constexpr std::chrono::milliseconds kRetryInterval{2000};
    };
}
