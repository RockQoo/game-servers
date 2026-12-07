#include "pch.h"
#include "Server/Core/Src/Network/Listener.h"
#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/SessionTracker.h"
#include "Server/Core/Src/Network/IoWorkerPool.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    namespace
    {
        [[noreturn]] void ThrowSocketError(const SOCKET socketToClose, const std::string& what)
        {
            const auto error = ::WSAGetLastError();
            if (socketToClose != INVALID_SOCKET)
            {
                ::closesocket(socketToClose);
            }
            throw CoreException(ECoreErrorCode::SystemError, what + ": " + std::to_string(error));
        }
    }

    void Listener::AcceptOperation::Discard()
    {
        if (acceptSocket != INVALID_SOCKET)
        {
            ::closesocket(acceptSocket);
            acceptSocket = INVALID_SOCKET;
        }
        keepAlive.reset();
    }

    Listener::Listener(IoWorker& acceptWorker, IoWorkerPool& sessionWorkers, const std::string& bindAddress,
                       const uint16_t port, IPacketHandler& handler, const PacketLimits limits, SessionTracker& tracker,
                       const TcpKeepAlive keepAlive)
        : _acceptWorker(acceptWorker)
        , _sessionWorkers(sessionWorkers)
        , _handler(handler)
        , _limits(limits)
        , _tracker(tracker)
        , _keepAlive(keepAlive)
    {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = ::htons(port);
        if (::inet_pton(AF_INET, bindAddress.c_str(), &address.sin_addr) != 1)
        {
            throw CoreException(ECoreErrorCode::InvalidArgument,
                                      "Listener: IPv4 주소가 아니다: " + bindAddress);
        }

        const SOCKET listenSocket = CreateOverlappedSocket();
        if (listenSocket == INVALID_SOCKET)
        {
            ThrowSocketError(INVALID_SOCKET, "listen 소켓 생성 실패");
        }

        // **SO_EXCLUSIVEADDRUSE 를 건다.** Windows 의 SO_REUSEADDR 는 다른 프로세스가 같은 포트에
        // 또 bind 하는 것을 허용해서, 서버를 두 번 띄워도 실패하지 않고 접속이 아무 쪽으로나 간다.
        // 이 옵션이면 이미 쓰는 포트에서 bind 가 실패해 기동이 멈춘다.
        const BOOL exclusive = TRUE;
        if (::setsockopt(listenSocket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                         reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == SOCKET_ERROR)
        {
            ThrowSocketError(listenSocket, "SO_EXCLUSIVEADDRUSE 설정 실패");
        }

        if (::bind(listenSocket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
        {
            ThrowSocketError(listenSocket, "bind 실패(포트 " + std::to_string(port) + ")");
        }

        if (::listen(listenSocket, SOMAXCONN) == SOCKET_ERROR)
        {
            ThrowSocketError(listenSocket, "listen 실패");
        }

        try
        {
            _acceptWorker.Associate(listenSocket);
        }
        catch (...)
        {
            ::closesocket(listenSocket);
            throw;
        }

        _listenSocket.store(listenSocket, std::memory_order_release);
    }

    Listener::~Listener()
    {
        Stop();
    }

    void Listener::Start()
    {
        DoAccept();
    }

    void Listener::Stop()
    {
        _stopped.store(true, std::memory_order_release);
        _retryTimer.Cancel();

        // listen 소켓을 닫으면 걸려 있던 AcceptEx 가 실패로 완료되고, OnAccept 가 _stopped 를 보고 끝낸다.
        const SOCKET listenSocket = _listenSocket.exchange(INVALID_SOCKET);
        if (listenSocket != INVALID_SOCKET)
        {
            ::closesocket(listenSocket);
        }
    }

    void Listener::DoAccept()
    {
        if (_stopped.load(std::memory_order_acquire))
        {
            return;
        }

        const SOCKET acceptSocket = CreateOverlappedSocket();
        if (acceptSocket == INVALID_SOCKET)
        {
            LOG.Error(ELogCategory::Network, "accept 소켓 생성 실패, 잠시 뒤 다시 받는다")
                .KV("Error", ::WSAGetLastError());
            ScheduleRetry();
            return;
        }

        _acceptOperation.ResetOverlapped();
        _acceptOperation.acceptSocket = acceptSocket;
        _acceptOperation.keepAlive = shared_from_this();

        DWORD bytes = 0;
        const BOOL ok = GetWinsockExtensions().acceptEx(
            _listenSocket.load(std::memory_order_acquire), acceptSocket, _acceptOperation.addressBuffer.data(),
            0, AcceptOperation::kAddressLength, AcceptOperation::kAddressLength, &bytes, &_acceptOperation);

        if (!ok)
        {
            const auto error = ::WSAGetLastError();
            if (error != ERROR_IO_PENDING)
            {
                _acceptOperation.Discard();
                if (_stopped.load(std::memory_order_acquire))
                {
                    return;   // Stop() 이 listen 소켓을 닫은 직후였다
                }
                LOG.Error(ELogCategory::Network, "AcceptEx 실패, 잠시 뒤 다시 받는다").KV("Error", error);
                ScheduleRetry();
            }
        }
    }

    void Listener::OnAccept(const DWORD error)
    {
        const SOCKET acceptSocket = _acceptOperation.acceptSocket;
        _acceptOperation.acceptSocket = INVALID_SOCKET;

        const SOCKET listenSocket = _listenSocket.load(std::memory_order_acquire);
        if (_stopped.load(std::memory_order_acquire) || listenSocket == INVALID_SOCKET)
        {
            ::closesocket(acceptSocket);
            return;   // Stop() 이 닫았다
        }

        if (error != 0)
        {
            // **곧바로 다시 걸지 않는다.** 소켓 고갈(WSAEMFILE/WSAENOBUFS)처럼 계속되는 오류에서는 즉시
            // 재시도가 같은 실패를 끝없이 되풀이하며 그 I/O 스레드를 태우고 로그를 쏟아낸다.
            ::closesocket(acceptSocket);
            LOG.Error(ELogCategory::Network, "accept 오류, 잠시 뒤 다시 받는다").KV("Error", error);
            ScheduleRetry();
            return;
        }

        // AcceptEx 로 받은 소켓은 listen 소켓의 속성을 물려받지 않은 상태라, 이 옵션을 걸어야
        // getpeername · shutdown 같은 일반 소켓 함수가 제대로 동작한다.
        ::setsockopt(acceptSocket, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT,
                     reinterpret_cast<const char*>(&listenSocket), sizeof(listenSocket));
        SetNoDelay(acceptSocket);
        static_cast<void>(SetKeepAlive(acceptSocket, _keepAlive));

        sockaddr* localAddress = nullptr;
        sockaddr* remoteAddress = nullptr;
        INT localLength = 0;
        INT remoteLength = 0;
        GetWinsockExtensions().getAcceptExSockaddrs(
            _acceptOperation.addressBuffer.data(), 0, AcceptOperation::kAddressLength, AcceptOperation::kAddressLength,
            &localAddress, &localLength, &remoteAddress, &remoteLength);

        // **세션은 accept 워커가 아니라 풀에서 고른 워커에 붙인다.** accept 자체는 가벼워 한 스레드로
        // 충분하고, 실제 부하가 걸리는 세션 송수신만 여러 워커로 나눈다.
        auto& sessionWorker = _sessionWorkers.Next();
        try
        {
            sessionWorker.Associate(acceptSocket);
        }
        catch (const std::exception& ex)
        {
            ::closesocket(acceptSocket);
            LOG.Error(ELogCategory::Network, "받은 연결을 워커에 붙이지 못했다").KV("Message", ex.what());
            DoAccept();
            return;
        }

        const auto session = std::make_shared<Session>(sessionWorker, acceptSocket, _nextSessionId.fetch_add(1),
                                                       _handler, FormatAddress(remoteAddress), _limits);
        if (!_tracker.Add(session))
        {
            return;   // 종료 중이다. 시작하지 않은 세션은 소멸자가 소켓을 닫는다
        }
        _handler.OnSessionOpened(session);
        session->Start();

        DoAccept();
    }

    void Listener::ScheduleRetry()
    {
        if (!_stopped.load(std::memory_order_acquire))
        {
            _retryTimer.ArmAfter(std::chrono::milliseconds(100));
        }
    }
}
