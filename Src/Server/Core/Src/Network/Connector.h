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

    // 나가는 TCP 연결(ConnectEx). 성공하면 Listener 와 같이 OnSessionOpened 를 부른다.
    // 최초 연결이 실패하는 동안만 재시도한다(기동 순서를 신경 쓰지 않게). 맺은 뒤 끊긴 연결의
    // 재연결은 없다(README "알고 있는 한계").
    class Connector final : public std::enable_shared_from_this<Connector>
    {
    public:
        using SPtr = std::shared_ptr<Connector>;

        Connector(IoWorker& worker, std::string host, const uint16_t port, IPacketHandler& handler,
                  const PacketLimits limits, SessionTracker& tracker);
        ~Connector();

        Connector(const Connector&) = delete;
        Connector& operator=(const Connector&) = delete;

        void Start();

        // 다른 스레드(종료 경로)에서 불린다. 여러 번 불려도 안전하다.
        void Stop();

        // Stop 뒤이고 도는 연결 완료 처리도 없다: 이 핸들러를 다시 부르지 않는다(열린 적 없는 연결의 핸들러를 지워도 된다).
        // 열린 연결이면 그 세션의 OnClosed 까지는 핸들러가 살아 있어야 한다.
        [[nodiscard]] bool IsHandlerReleased() const noexcept
        {
            // 순서 보장(seq_cst): OnConnect 는 세고 나서 _stopped 를 보고, 여기는 _stopped 를 보고 나서 센다.
            return _stopped.load() && _callbacksRunning.load() == 0;
        }

        // 맺었거나 그만뒀다: 더 할 일이 없어 Service 가 목록에서 뺀다.
        [[nodiscard]] bool IsFinished() const noexcept
        {
            return _finished.load(std::memory_order_acquire) || _stopped.load(std::memory_order_acquire);
        }

    private:
        struct ConnectOperation final : IoOperation
        {
            explicit ConnectOperation(Connector& owner) : connector(owner) {}

            void Complete(DWORD /*bytesTransferred*/, const DWORD error) override
            {
                const SPtr self = std::move(keepAlive);
                connector.OnConnect(error);
            }

            void Discard() override;

            Connector& connector;
            SPtr keepAlive;
        };

        // Start() 를 부른 스레드나 재시도 타이머 스레드에서 돈다.
        void DoConnect();
        void OnConnect(DWORD error);
        void HandleConnect(DWORD error);
        void ScheduleRetry();

        IoWorker& _worker;
        std::string _host;
        uint16_t _port;
        IPacketHandler& _handler;
        const PacketLimits _limits;
        SessionTracker& _tracker;

        // Stop() 과 완료 처리 중 먼저 꺼낸(exchange) 쪽이 닫는다.
        std::atomic<SOCKET> _connectSocket{INVALID_SOCKET};
        std::atomic<bool> _stopped{false};
        std::atomic<bool> _finished{false};
        std::atomic<int> _callbacksRunning{0};
        std::atomic<SessionId> _nextSessionId{1};

        ConnectOperation _connectOperation{*this};
        ThreadpoolTimer _retryTimer{[this] { DoConnect(); }};

        static constexpr std::chrono::milliseconds kRetryInterval{2000};
    };
}
