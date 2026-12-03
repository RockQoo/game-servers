#include "pch.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/SendStats.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"
#include "Server/Core/Src/Packet/PacketFramer.h"
#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    namespace
    {
        // 상대가 정상적으로 끊었다(수신 0바이트). OnClosed 에 넘기는 이유 값이다.
        constexpr DWORD kGracefulClose = WSAEDISCON;
    }

    Session::Session(IoWorker& worker, const SOCKET socket, const SessionId id, IPacketHandler& handler,
                     std::string remoteAddress)
        : _worker(worker)
        , _socket(socket)
        , _id(id)
        , _handler(handler)
        , _remoteAddress(std::move(remoteAddress))
    {
    }

    Session::~Session()
    {
        // 시작하지 못하고 버려진 세션(Start 전에 해제)이면 소켓이 아직 열려 있다.
        if (_socket != INVALID_SOCKET)
        {
            ::closesocket(_socket);
        }

        // 연결이 죽어 못 보낸 채로 남은 몫을 계측에서 뺀다. **안 빼면 전체 적체 카운터가
        // 영영 안 내려간다.** 여기 올 때는 걸린 작업이 전부 끝난 뒤라 큐가 더 안 바뀐다.
        size_t droppedBytes = 0;
        for (const auto& frame : _sendQueue)
        {
            droppedBytes += frame.size();
        }
        SendStats::Instance().OnDropped(_sendQueue.size(), droppedBytes);
    }

    void Session::Start()
    {
        // **첫 수신도 워커 스레드에서 건다.** Start 는 accept·connect 완료 스레드에서 불리는데,
        // 그 직전 OnSessionOpened 가 Close 를 불렀다면(접속 거절) 소켓 닫기는 워커에서 돈다.
        // 여기서 바로 WSARecv 를 걸면 같은 소켓을 두 스레드가 동시에 만진다.
        _worker.Post([self = shared_from_this()]
        {
            if (self->_closed.load(std::memory_order_acquire))
            {
                return;
            }
            self->DoRead();
        });
    }

    void Session::Close()
    {
        if (_closed.exchange(true))
        {
            return;
        }

        // 소켓 닫기와 종료 통지를 워커에서 한다. 걸려 있던 수신·송신은 소켓이 닫히며 실패로 완료돼
        // HandleClose 로 다시 들어오지만, 통지는 _closeNotified 가 한 번으로 막는다.
        _worker.Post([self = shared_from_this()]
        {
            self->HandleClose(MakeSystemError(ERROR_OPERATION_ABORTED));
        });
    }

    void Session::SendPacket(const uint16_t packetId, const std::span<const byte> payload)
    {
        if (_closed.load(std::memory_order_acquire))
        {
            return;
        }

        // BuildFrame이 상한 초과를 예외로 알린다. **여기서 잡아야 한다** -- SendPacket은
        // I/O 스레드에서도 불리고, 새어나간 예외는 그 스레드를 잡아줄 곳 없이 죽여서
        // 프로세스가 std::terminate로 끝난다(IoWorker::Run 은 핸들러 예외를 잡지 않는다).
        // 그 패킷 하나만 버리고 연결은 살린다 -- 어차피 보냈어도 받는 쪽이 끊었을 것이고,
        // 이렇게 하면 **보낸 쪽 로그에 원인이 남는다.**
        std::vector<byte> frame;
        try
        {
            frame = BuildFrame(packetId, payload);
        }
        catch (const CoreException& ex)
        {
            LOG.Error(ELogCategory::Packet, "패킷이 너무 커서 보내지 않는다")
                .KV("SessionId", _id).KV("PacketId", packetId)
                .KV("PayloadBytes", payload.size()).KV("Message", ex.what());
            return;
        }

        Enqueue(std::move(frame));
    }

    void Session::SendFrames(const std::span<const byte> frames)
    {
        if (_closed.load(std::memory_order_acquire) || frames.empty())
        {
            return;
        }

        // 이미 프레임이라 BuildFrame 을 거치지 않는다 -- 상한 검사도 만든 쪽이 이미 했다.
        Enqueue(std::vector<byte>(frames.begin(), frames.end()));
    }

    void Session::Enqueue(std::vector<byte> frame)
    {
        // 큐에 넣는 일(그리고 _sendQueue/_writing 접근)은 항상 워커 스레드에서 한다. SendPacket 을
        // 어느 스레드에서 불렀든 상관없이, 이 덕분에 크로스 스레드 전송이 락 없이 안전하다.
        _worker.Post([self = shared_from_this(), frame = std::move(frame)]() mutable
        {
            const auto alreadyWriting = self->_writing;
            const auto frameBytes = frame.size();
            self->_sendQueue.push_back(std::move(frame));

            // 워커 스레드라 이 세션의 큐 길이는 여기서 정확하다. 합산만 프로세스 전역이다.
            SendStats::Instance().OnEnqueue(self->_id, self->_sendQueue.size(), frameBytes);

            if (!alreadyWriting)
            {
                self->DoWrite();
            }
        });
    }

    void Session::DoRead()
    {
        if (_socket == INVALID_SOCKET)
        {
            return;
        }

        _recvOperation.ResetOverlapped();
        _recvOperation.keepAlive = shared_from_this();

        WSABUF buffer{};
        buffer.buf = reinterpret_cast<CHAR*>(_receiveBuffer.data());
        buffer.len = static_cast<ULONG>(_receiveBuffer.size());
        DWORD flags = 0;

        // 바로 끝나도(0 반환) 완료는 똑같이 포트로 온다(FILE_SKIP_COMPLETION_PORT_ON_SUCCESS 를 켜지
        // 않았다). 그래서 성공 경로가 하나뿐이다 -- 완료 핸들러 OnRecv.
        if (::WSARecv(_socket, &buffer, 1, nullptr, &flags, &_recvOperation, nullptr) == SOCKET_ERROR)
        {
            const auto error = static_cast<DWORD>(::WSAGetLastError());
            if (error != WSA_IO_PENDING)
            {
                _recvOperation.keepAlive.reset();
                HandleClose(MakeSystemError(error));
            }
        }
    }

    void Session::OnRecv(const DWORD bytesTransferred, const DWORD error)
    {
        if (error != 0)
        {
            HandleClose(MakeSystemError(error));
            return;
        }
        if (bytesTransferred == 0)
        {
            HandleClose(MakeSystemError(kGracefulClose));
            return;
        }

        try
        {
            _packetBuffer.Append(std::span(_receiveBuffer.data(), bytesTransferred));

            PacketHeader header{};
            std::vector<byte> payload;
            while (_packetBuffer.TryExtract(header, payload))
            {
                _handler.OnPacket(shared_from_this(), header, payload);
            }
        }
        catch (const CoreException& ex)
        {
            LOG.Error(ELogCategory::Packet, "패킷 프레이밍 오류")
                .KV("SessionId", _id)
                .KV("Code", static_cast<int32_t>(ex.Code()))
                .KV("Message", ex.what());
            HandleClose(std::make_error_code(std::errc::protocol_error));
            return;
        }
        catch (const std::exception& ex)
        {
            LOG.Error(ELogCategory::Network, "알 수 없는 오류")
                .KV("SessionId", _id)
                .KV("Message", ex.what());
            HandleClose(std::make_error_code(std::errc::protocol_error));
            return;
        }

        DoRead();
    }

    void Session::DoWrite()
    {
        if (_socket == INVALID_SOCKET)
        {
            // 이미 닫혔다. 남은 큐는 소멸자가 계측에서 뺀다.
            _writing = false;
            return;
        }

        _writing = true;

        auto& front = _sendQueue.front();
        _sendOperation.ResetOverlapped();
        _sendOperation.keepAlive = shared_from_this();

        WSABUF buffer{};
        buffer.buf = reinterpret_cast<CHAR*>(front.data() + _sendOffset);
        buffer.len = static_cast<ULONG>(front.size() - _sendOffset);

        if (::WSASend(_socket, &buffer, 1, nullptr, 0, &_sendOperation, nullptr) == SOCKET_ERROR)
        {
            const auto error = static_cast<DWORD>(::WSAGetLastError());
            if (error != WSA_IO_PENDING)
            {
                _sendOperation.keepAlive.reset();
                HandleClose(MakeSystemError(error));
            }
        }
    }

    void Session::OnSent(const DWORD bytesTransferred, const DWORD error)
    {
        if (error != 0)
        {
            HandleClose(MakeSystemError(error));
            return;
        }

        // **부분 완료면 나머지를 다시 건다.** TCP 겹친 송신은 보통 버퍼 전체가 나간 뒤 완료되지만,
        // 그것은 보장이 아니다. 남은 바이트를 버리면 받는 쪽 프레임이 깨진다.
        _sendOffset += bytesTransferred;
        if (_sendOffset < _sendQueue.front().size())
        {
            DoWrite();
            return;
        }

        SendStats::Instance().OnSent(_sendQueue.front().size());
        _sendQueue.pop_front();
        _sendOffset = 0;

        if (!_sendQueue.empty())
        {
            DoWrite();
        }
        else
        {
            _writing = false;
        }
    }

    void Session::HandleClose(const std::error_code& ec)
    {
        _closed.store(true, std::memory_order_release);

        // 소켓을 닫으면 걸려 있던 수신·송신이 실패로 완료돼 이 워커로 돌아온다. 그때 붙잡고 있던
        // keepAlive 를 놓으므로, 마지막 작업이 돌아온 뒤에야 세션이 해제된다.
        if (_socket != INVALID_SOCKET)
        {
            ::shutdown(_socket, SD_BOTH);
            ::closesocket(_socket);
            _socket = INVALID_SOCKET;
        }

        // 상대가 끊었든(수신 실패) 우리가 끊었든(Close) 통지는 정확히 한 번이다.
        if (!_closeNotified.exchange(true))
        {
            _handler.OnClosed(shared_from_this(), ec);
        }
    }
}
