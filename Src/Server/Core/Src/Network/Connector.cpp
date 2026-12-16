#include "pch.h"
#include "Server/Core/Src/Network/Connector.h"
#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/SessionTracker.h"
#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"

namespace Core
{
    void Connector::ConnectOperation::Discard()
    {
        const SOCKET socket = owner._connectSocket.exchange(INVALID_SOCKET);
        if (socket != INVALID_SOCKET)
        {
            ::closesocket(socket);
        }
        keepAlive.reset();
    }

    Connector::Connector(IoWorker& worker, std::string host, const uint16_t port, IPacketHandler& handler,
                         const PacketLimits limits, SessionTracker& tracker)
        : _worker(worker)
        , _host(std::move(host))
        , _port(port)
        , _handler(handler)
        , _limits(limits)
        , _tracker(tracker)
    {
    }

    Connector::~Connector()
    {
        Stop();
    }

    void Connector::Start()
    {
        DoConnect();
    }

    void Connector::Stop()
    {
        _isStopped.store(true);
        _retryTimer.Cancel();

        // 닫으면 걸린 ConnectEx 가 실패로 완료되고 OnConnect 가 _isStopped 를 본다.
        const SOCKET socket = _connectSocket.exchange(INVALID_SOCKET);
        if (socket != INVALID_SOCKET)
        {
            ::closesocket(socket);
        }
    }

    void Connector::DoConnect()
    {
        if (_isStopped.load(std::memory_order_acquire))
        {
            return;
        }

        // 블로킹이지만 기동 때와 재시도(2초)마다 한 번이라 별도 스레드로 빼지 않는다.
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        addrinfo* resolved = nullptr;
        if (const int32_t result = ::getaddrinfo(_host.c_str(), std::to_string(_port).c_str(), &hints, &resolved);
            result != 0 || resolved == nullptr)
        {
            LOG.Warning(ELogCategory::Network, "주소 확인 실패, 재시도 예정")
                .KV("Host", _host).KV("Port", _port).KV("Error", result);
            ScheduleRetry();
            return;
        }
        sockaddr_in target{};
        std::memcpy(&target, resolved->ai_addr, sizeof(target));
        ::freeaddrinfo(resolved);

        const SOCKET socket = CreateOverlappedSocket();
        if (socket == INVALID_SOCKET)
        {
            LOG.Warning(ELogCategory::Network, "소켓 생성 실패, 재시도 예정").KV("Error", ::WSAGetLastError());
            ScheduleRetry();
            return;
        }

        // ConnectEx 는 bind 된 소켓만 받는다.
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = INADDR_ANY;
        local.sin_port = 0;
        if (::bind(socket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
        {
            LOG.Warning(ELogCategory::Network, "bind 실패, 재시도 예정").KV("Error", ::WSAGetLastError());
            ::closesocket(socket);
            ScheduleRetry();
            return;
        }

        try
        {
            _worker.Associate(socket);
        }
        catch (const std::exception& ex)
        {
            LOG.Warning(ELogCategory::Network, "완료 포트 연결 실패, 재시도 예정").KV("Message", ex.what());
            ::closesocket(socket);
            ScheduleRetry();
            return;
        }

        _connectSocket.store(socket);
        // Stop 이 처음 검사 뒤에 지나갔으면 이 소켓을 못 봤다: 걸면 멈춘 완료 포트에 남아 keepAlive 가 이 객체를 놓지 않는다.
        // 순서 보장(seq_cst): 여기는 넣고 나서 _isStopped 를 보고, Stop 은 세우고 나서 꺼낸다. 먼저 꺼낸 쪽이 닫는다.
        if (_isStopped.load())
        {
            if (const SOCKET taken = _connectSocket.exchange(INVALID_SOCKET); taken != INVALID_SOCKET)
            {
                ::closesocket(taken);
            }
            return;
        }
        _connectOperation.ResetOverlapped();
        _connectOperation.keepAlive = shared_from_this();

        const BOOL ok = GetWinsockExtensions().connectEx(socket, reinterpret_cast<const sockaddr*>(&target),
                                                         sizeof(target), nullptr, 0, nullptr, &_connectOperation);
        if (!ok)
        {
            const auto error = ::WSAGetLastError();
            if (error != ERROR_IO_PENDING)
            {
                _connectOperation.Discard();
                LOG.Warning(ELogCategory::Network, "ConnectEx 실패, 재시도 예정")
                    .KV("Host", _host).KV("Port", _port).KV("Error", error);
                ScheduleRetry();
            }
        }
    }

    void Connector::OnConnect(DWORD /*bytesTransferred*/, const DWORD error)
    {
        // _isStopped 를 보기 전에 센다: Stop 을 못 본 완료 처리가 핸들러를 부르는 동안 IsHandlerReleased 가 거짓이게.
        _callbacksRunning.fetch_add(1);
        HandleConnect(error);
        _callbacksRunning.fetch_sub(1);
    }

    void Connector::HandleConnect(const DWORD error)
    {
        // Stop() 이 먼저 꺼내 닫았으면 여기는 INVALID_SOCKET 을 받는다.
        const SOCKET socket = _connectSocket.exchange(INVALID_SOCKET);
        if (_isStopped.load() || socket == INVALID_SOCKET)
        {
            if (socket != INVALID_SOCKET)
            {
                ::closesocket(socket);
            }
            return;
        }

        if (error != 0)
        {
            ::closesocket(socket);
            LOG.Warning(ELogCategory::Network, "연결 실패, 재시도 예정")
                .KV("Host", _host).KV("Port", _port).KV("Error", error);
            ScheduleRetry();
            return;
        }

        // ConnectEx 소켓은 이것 없이는 getpeername·shutdown 이 제대로 동작하지 않는다.
        ::setsockopt(socket, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, nullptr, 0);
        SetNoDelay(socket);

        LOG.Info(ELogCategory::Network, "연결 성공").KV("Host", _host).KV("Port", _port);
        const auto session = std::make_shared<Session>(_worker, socket, _nextSessionId.fetch_add(1), _handler,
                                                       _host + ":" + std::to_string(_port), _limits);
        if (!_tracker.TryAdd(session))
        {
            _isFinished.store(true, std::memory_order_release);
            // 종료 중이다. 시작하지 않은 세션은 소멸자가 소켓을 닫는다
            return;
        }
        _handler.OnSessionOpened(session);
        // 열림 통지 뒤에 세운다: "맺었다"를 보고 핸들러에 링크가 없으면 다시 연결하는 쪽(BotServer)이 두 번째 연결을 열지 않게.
        // 재현: ConnectorTest.FinishedIsSetOnlyAfterTheOpenCallbackReturns
        _isFinished.store(true, std::memory_order_release);
        session->Start();
    }

    void Connector::ScheduleRetry()
    {
        if (!_isStopped.load(std::memory_order_acquire))
        {
            _retryTimer.ArmAfter(kRetryInterval);
        }
    }
}
