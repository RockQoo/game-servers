#include "pch.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/SendStats.h"
#include "Server/Core/Src/Network/TrafficStats.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"
#include "Server/Core/Src/Packet/PacketFramer.h"
#include "Server/Core/Src/Base/CoreException.h"

namespace Core
{
    namespace
    {
        constexpr DWORD kGracefulClose = WSAEDISCON;

        // 다 보낸 송신 버퍼가 이보다 크면 용량을 놓는다(한 번 밀린 큰 용량을 계속 들지 않게).
        constexpr size_t kKeptSendCapacity = 4 * 1024 * 1024;
    }

    Session::Session(IoWorker& worker, const SOCKET socket, const SessionId id, IPacketHandler& handler,
                     std::string remoteAddress, const PacketLimits limits)
        : _worker(worker)
        , _socket(socket)
        , _id(id)
        , _handler(handler)
        , _remoteAddress(std::move(remoteAddress))
        , _limits(limits)
    {
        CountAlloc(EAllocSite::Session);
    }

    Session::~Session()
    {
        // Start 전에 버려진 세션이면 소켓이 아직 열려 있다.
        if (_socket != INVALID_SOCKET)
        {
            ::closesocket(_socket);
        }

        // 못 보낸 몫을 계측에서 뺀다(안 빼면 전체 적체 카운터가 영영 안 내려간다).
        // 여기선 걸린 작업이 다 끝나 버퍼가 더 안 바뀐다.
        SendStats::Instance().OnDropped(_pendingFrames + _sendingFrames, _pendingBytes.size() + _sendingBytes.size());
    }

    void Session::Start()
    {
        // 첫 수신도 워커에서 건다: OnSessionOpened 가 Close 했으면 소켓 닫기가 워커에서 도는데,
        // 여기(accept·connect 완료 스레드)서 WSARecv 를 걸면 같은 소켓을 두 스레드가 만진다.
        _worker.Post([self = shared_from_this()]
        {
            if (self->_isClosed.load(std::memory_order_acquire))
            {
                return;
            }
            self->DoRead();
        });
    }

    void Session::Close()
    {
        if (_isClosed.exchange(true))
        {
            return;
        }

        // 소켓은 워커에서만 만진다. 걸린 작업이 실패로 완료돼 HandleClose 에 다시 와도 통지는 _isCloseNotified 가 한 번으로 막는다.
        _worker.Post([self = shared_from_this()]
        {
            self->HandleClose(MakeSystemError(ERROR_OPERATION_ABORTED));
        });
    }

    bool Session::TrySendPacket(const uint16_t packetId, const std::span<const byte> payloadBytes)
    {
        if (_isClosed.load(std::memory_order_acquire))
        {
            return false;
        }

        // 여기서 잡아야 한다: I/O 스레드에서 새면 IoWorker::Run 이 안 잡아 std::terminate 로 끝난다.
        // 패킷 하나만 버리고 연결은 살린다(보낸 쪽 로그에 원인이 남는다).
        std::vector<byte> frameBytes;
        try
        {
            frameBytes = BuildFrame(packetId, payloadBytes, _limits.maxSendBody);
        }
        catch (const CoreException& ex)
        {
            LOG.Error(ELogCategory::Packet, "패킷이 너무 커서 보내지 않는다")
                .KV("SessionId", _id).KV("PacketId", packetId)
                .KV("PayloadBytes", payloadBytes.size()).KV("MaxSendBody", _limits.maxSendBody)
                .KV("Message", ex.what());
            return false;
        }

        Enqueue(frameBytes);
        return true;
    }

    void Session::SendFrames(const std::span<const byte> frames)
    {
        if (_isClosed.load(std::memory_order_acquire) || frames.empty())
        {
            return;
        }

        // 다른 상한으로 만들었거나 경계가 안 맞으면 받는 쪽이 끊으므로 헤더만 건너뛰며 한 번 더 본다.
        if (!IsFramedWithinLimit(frames, _limits.maxSendBody))
        {
            LOG.Error(ELogCategory::Packet, "미리 만든 프레임이 보내기 상한을 넘거나 경계가 맞지 않아 보내지 않는다")
                .KV("SessionId", _id).KV("Bytes", frames.size()).KV("MaxSendBody", _limits.maxSendBody);
            return;
        }
        Enqueue(frames);
    }

    void Session::Enqueue(const std::span<const byte> frames)
    {
        // 어느 스레드에서나 불린다. Flush 는 안 들어가 있을 때만 넣어 Post 가 프레임마다가 아니라 묶음마다 한 번이다.
        size_t queuedFrames = 0;
        bool needsFlush = false;
        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            _pendingBytes.insert(_pendingBytes.end(), frames.begin(), frames.end());
            ++_pendingFrames;
            queuedFrames = ++_queuedFrames;
            needsFlush = !_isFlushPosted;
            _isFlushPosted = true;
        }

        SendStats::Instance().OnEnqueue(_id, queuedFrames, frames.size());
        TrafficStats::Instance().OnEnqueued(frames.size());

        if (needsFlush)
        {
            _worker.Post([self = shared_from_this()] { self->Flush(); });
        }
    }

    void Session::Flush()
    {
        // 먼저 표시를 내린다: 이 뒤에 붙는 것은 새 Flush 를 넣거나 걸린 송신의 완료(OnSent)가 가져간다.
        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            _isFlushPosted = false;
        }

        if (_isWriting)
        {
            return;
        }
        StartNextBatch();
    }

    void Session::StartNextBatch()
    {
        // 전제: _sendingBytes 은 비어 있다.
        if (_socket == INVALID_SOCKET)
        {
            // 남은 것은 소멸자가 계측에서 뺀다.
            _isWriting = false;
            return;
        }

        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            std::swap(_pendingBytes, _sendingBytes);
            _sendingFrames = _pendingFrames;
            _pendingFrames = 0;
        }

        if (_sendingBytes.empty())
        {
            _isWriting = false;
            return;
        }

        _sendOffset = 0;
        DoWrite();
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
        buffer.buf = reinterpret_cast<CHAR*>(_receiveBytes.data());
        buffer.len = static_cast<ULONG>(_receiveBytes.size());
        DWORD flags = 0;

        // 바로 끝나도 완료는 포트로 온다(FILE_SKIP_COMPLETION_PORT_ON_SUCCESS 안 켬). 성공 경로는 OnRecv 하나다.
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

        // 다른 스레드의 Close(예: Service::Stop)는 다음 수신을 건 뒤에 올 수 있어 그 수신이 데이터와 함께 끝날 수 있다.
        // 꺼내지 않을 바이트를 쌓지 않는다. 재현: SessionReceiveAfterCloseTest
        if (_isClosed.load(std::memory_order_acquire))
        {
            return;
        }

        try
        {
            _packetBuffer.Append(std::span(_receiveBytes.data(), bytesTransferred));

            // 처리기가 Close 했으면 같은 조각의 남은 프레임을 꺼내지 않는다: Close 는 닫기를 워커에 넣을 뿐이라
            // 루프가 돌면 끊기로 한 연결의 뒤 패킷(Gateway 금지 패킷 뒤에 붙인 것)이 처리기로 간다.
            PacketHeader header{};
            std::vector<byte> payloadBytes;
            size_t frames = 0;
            size_t payloadGrowths = 0;
            while (!_isClosed.load(std::memory_order_acquire))
            {
                const auto capacityBefore = payloadBytes.capacity();
                if (!_packetBuffer.TryExtract(header, payloadBytes))
                {
                    break;
                }
                ++frames;
                payloadGrowths += payloadBytes.capacity() != capacityBefore ? 1 : 0;
                _handler.OnPacket(shared_from_this(), header, payloadBytes);
            }
            // payloadBytes 는 프레임들이 같이 써서 할당은 프레임 수가 아니라 용량이 커진 횟수다(본문 복사는 LaneMessage 가 센다).
            TrafficStats::Instance().OnReceived(bytesTransferred, frames);
            CountAlloc(EAllocSite::RecvPayload, payloadGrowths);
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

        // 닫기로 했으면 다음 수신을 걸지 않는다: 소켓이 아직 열려 있어 쓸모없는 바이트를 받고 세션 수명도 더 잡는다.
        // 종료 통지는 Close 가 넣은 HandleClose 가 한다. 재현: CloseInsideHandlerDoesNotPostTheNextReceive
        if (_isClosed.load(std::memory_order_acquire))
        {
            return;
        }
        DoRead();
    }

    void Session::DoWrite()
    {
        if (_socket == INVALID_SOCKET)
        {
            // 남은 버퍼는 소멸자가 계측에서 뺀다.
            _isWriting = false;
            return;
        }

        _isWriting = true;

        _sendOperation.ResetOverlapped();
        _sendOperation.keepAlive = shared_from_this();

        // ULONG 을 넘으면 나눠 건다(나머지는 부분 완료와 같은 길).
        WSABUF buffer{};
        buffer.buf = reinterpret_cast<CHAR*>(_sendingBytes.data() + _sendOffset);
        buffer.len = static_cast<ULONG>(std::min<size_t>(_sendingBytes.size() - _sendOffset,
                                                         std::numeric_limits<ULONG>::max()));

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

        // 전체 완료는 보장이 아니다. 남은 바이트를 버리면 받는 쪽 프레임이 깨진다.
        _sendOffset += bytesTransferred;
        if (_sendOffset < _sendingBytes.size())
        {
            DoWrite();
            return;
        }

        SendStats::Instance().OnSent(_sendingFrames, _sendingBytes.size());
        TrafficStats::Instance().OnSent(_sendingBytes.size());
        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            _queuedFrames -= _sendingFrames;
        }
        _sendingFrames = 0;
        _sendOffset = 0;

        // 함정: "= {}" 는 initializer_list 대입이라 용량이 남는다. 빈 vector 를 이동 대입해야 놓는다.
        if (_sendingBytes.capacity() > kKeptSendCapacity)
        {
            _sendingBytes = std::vector<byte>{};
        }
        else
        {
            _sendingBytes.clear();
        }

        StartNextBatch();
    }

    void Session::HandleClose(const std::error_code& ec)
    {
        _isClosed.store(true, std::memory_order_release);

        // 걸린 작업은 실패로 완료돼 돌아오며 keepAlive 를 놓으므로, 마지막 작업이 돌아온 뒤에야 세션이 해제된다.
        if (_socket != INVALID_SOCKET)
        {
            ::shutdown(_socket, SD_BOTH);
            ::closesocket(_socket);
            _socket = INVALID_SOCKET;
        }

        if (!_isCloseNotified.exchange(true))
        {
            _handler.OnClosed(shared_from_this(), ec);
        }
    }

    bool IsClosedLocally(const std::error_code& reason) noexcept
    {
        // Close() 만 이 값으로 HandleClose 를 부른다. 상대 끊김·오류가 먼저 오면 그 이유로 통지되고 이 값은 _isCloseNotified 에 막힌다.
        return reason == MakeSystemError(ERROR_OPERATION_ABORTED);
    }
}
