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

    // AcceptEx 로 받는 루프. 세션마다 풀에서 라운드로빈으로 워커를 고른다. IPv4 만 받고,
    // 잘못된 주소·이미 쓰는 포트면 생성자에서 예외(기동 실패).
    // AcceptEx 는 한 번에 하나만 건다: 이 규모엔 충분하고, 접속이 몰리는 공개 포트라면 여러 개를 미리 거는 것이 정석이다.
    class Listener final : public std::enable_shared_from_this<Listener>
    {
    public:
        using SPtr = std::shared_ptr<Listener>;

        // 자세히: Service::AddListener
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
                const SPtr self = std::move(keepAlive);
                listener.OnAccept(error);
            }

            void Discard() override;

            Listener& listener;
            SPtr keepAlive;

            SOCKET acceptSocket{INVALID_SOCKET};

            // AcceptEx 문서 규칙: 주소마다 "주소 크기 + 16".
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

        // Stop() 이 다른 스레드에서 닫으므로 원자값이다.
        std::atomic<SOCKET> _listenSocket{INVALID_SOCKET};
        std::atomic<bool> _stopped{false};
        std::atomic<SessionId> _nextSessionId{1};

        AcceptOperation _acceptOperation{*this};

        // accept 실패 뒤 잠시 쉰다: 소켓 고갈 같은 지속 오류에서 바쁜 루프·로그 폭주를 막는다.
        ThreadpoolTimer _retryTimer{[this] { DoAccept(); }};
    };
}
