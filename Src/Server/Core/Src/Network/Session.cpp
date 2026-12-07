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
        // 상대가 정상적으로 끊었다(수신 0바이트). OnClosed 에 넘기는 이유 값이다.
        constexpr DWORD kGracefulClose = WSAEDISCON;

        // 다 보낸 송신 버퍼가 이보다 크면 용량을 놓는다(평소 묶음은 이보다 훨씬 작다).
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
        CountAlloc(EAllocSite::Session);   // 부하 지표(켰을 때만): 연결 객체 하나(받기 버퍼·주소 문자열 포함)
    }

    Session::~Session()
    {
        // 시작하지 못하고 버려진 세션(Start 전에 해제)이면 소켓이 아직 열려 있다.
        if (_socket != INVALID_SOCKET)
        {
            ::closesocket(_socket);
        }

        // 연결이 죽어 못 보낸 채로 남은 몫을 계측에서 뺀다. **안 빼면 전체 적체 카운터가
        // 영영 안 내려간다.** 여기 올 때는 걸린 작업이 전부 끝났고 세션을 쥔 곳도 없어 버퍼가 더 안 바뀐다.
        SendStats::Instance().OnDropped(_pendingFrames + _sendingFrames, _pending.size() + _sending.size());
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
            frame = BuildFrame(packetId, payload, _limits.maxSendBody);
        }
        catch (const CoreException& ex)
        {
            LOG.Error(ELogCategory::Packet, "패킷이 너무 커서 보내지 않는다")
                .KV("SessionId", _id).KV("PacketId", packetId)
                .KV("PayloadBytes", payload.size()).KV("MaxSendBody", _limits.maxSendBody).KV("Message", ex.what());
            return;
        }

        Enqueue(frame);
    }

    void Session::SendFrames(const std::span<const byte> frames)
    {
        if (_closed.load(std::memory_order_acquire) || frames.empty())
        {
            return;
        }

        // 이미 프레임이라 BuildFrame 을 거치지 않는다. 만든 쪽이 같은 상한으로 BuildFrame 했겠지만, 다른 상한으로 만들었거나
        // 덩어리가 프레임 경계에 맞지 않으면 받는 쪽이 끊으므로 헤더만 건너뛰며 한 번 더 본다(본문은 읽지 않아 싸다).
        if (!FramesFitLimit(frames, _limits.maxSendBody))
        {
            LOG.Error(ELogCategory::Packet, "미리 만든 프레임이 보내기 상한을 넘거나 경계가 맞지 않아 보내지 않는다")
                .KV("SessionId", _id).KV("Bytes", frames.size()).KV("MaxSendBody", _limits.maxSendBody);
            return;
        }
        Enqueue(frames);
    }

    void Session::Enqueue(const std::span<const byte> frames)
    {
        // 어느 스레드에서나 불린다. 잠금 안에서 붙이기만 하고, Flush 는 이미 들어가 있지 않을 때만 넣는다.
        // 그래서 워커로 건너가는 일(Post)이 프레임마다가 아니라 묶음마다 한 번이다.
        size_t queuedFrames = 0;
        bool needFlush = false;
        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            _pending.insert(_pending.end(), frames.begin(), frames.end());
            ++_pendingFrames;
            queuedFrames = ++_queuedFrames;
            needFlush = !_flushPosted;
            _flushPosted = true;
        }

        SendStats::Instance().OnEnqueue(_id, queuedFrames, frames.size());
        TrafficStats::Instance().OnEnqueued(frames.size());

        if (needFlush)
        {
            _worker.Post([self = shared_from_this()] { self->Flush(); });
        }
    }

    void Session::Flush()
    {
        // 워커 스레드. 먼저 표시를 내린다: 이 뒤에 붙는 것은 새 Flush 를 넣거나, 걸린 송신의 완료가 가져간다.
        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            _flushPosted = false;
        }

        // 송신이 걸려 있으면 그 완료(OnSent)가 그사이 쌓인 것을 한 번에 가져간다.
        if (_writing)
        {
            return;
        }
        StartNextBatch();
    }

    void Session::StartNextBatch()
    {
        // 워커 스레드. _sending 은 비어 있다(처음이거나 앞 묶음이 다 나갔다).
        if (_socket == INVALID_SOCKET)
        {
            // 닫혔다. 남은 것은 버퍼에 둔 채 소멸자가 계측에서 뺀다.
            _writing = false;
            return;
        }

        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            std::swap(_pending, _sending);
            _sendingFrames = _pendingFrames;
            _pendingFrames = 0;
        }

        if (_sending.empty())
        {
            _writing = false;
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

        // **이미 닫기로 한 연결이면 받은 바이트를 버린다.** 처리기 안 Close 는 다음 수신을 걸지 않지만(아래), 다른 스레드의 Close
        // (예: Service::Stop 의 CloseAll)는 다음 수신을 건 뒤에 올 수 있어 그 수신이 닫기(HandleClose)보다 먼저 데이터와 함께 끝날 수 있다.
        // 꺼내지 않을 바이트를 받기 버퍼에 쌓지 않는다. 닫기·종료 통지는 Close 가 넣은 HandleClose 가 그대로 한다.
        // NetworkTests SessionReceiveAfterCloseTest.
        if (_closed.load(std::memory_order_acquire))
        {
            return;
        }

        try
        {
            _packetBuffer.Append(std::span(_receiveBuffer.data(), bytesTransferred));

            // **처리기가 Close 했으면 같은 조각의 남은 프레임은 꺼내지 않는다.** Close 는 소켓 닫기를 워커에 넣을 뿐이라
            // 이 루프는 그대로 돌 수 있는데, 그러면 끊기로 한 연결의 뒤 패킷(예: Gateway 금지 패킷 뒤에 붙여 보낸 것)이
            // 처리기로 간다. 닫기로 한 연결에서 받은 것은 더 믿지 않는다(다음 수신도 걸지 않는다 -- 아래).
            PacketHeader header{};
            std::vector<byte> payload;
            size_t frames = 0;
            size_t payloadGrowths = 0;
            while (!_closed.load(std::memory_order_acquire))
            {
                const auto capacityBefore = payload.capacity();
                if (!_packetBuffer.TryExtract(header, payload))
                {
                    break;
                }
                ++frames;
                payloadGrowths += payload.capacity() != capacityBefore ? 1 : 0;
                _handler.OnPacket(shared_from_this(), header, payload);
            }
            // 부하 지표(켰을 때만): 수신 처리량과 본문 버퍼 할당. payload 는 이 수신의 프레임들이 같이 쓰고(처리기에는 span 으로 간다)
            // 용량이 모자랄 때만 새로 잡으므로, 할당은 프레임 수가 아니라 용량이 커진 횟수다(12-07 리뷰 C1-07 -- 처리기가 넘기는 본문 복사는
            // PushMsg 의 LaneMessage 가 센다).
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

        // **닫기로 했으면 다음 수신을 걸지 않는다.** Close 는 닫기(HandleClose)를 워커에 넣기만 해 소켓이 아직 열려 있으므로,
        // 걸면 그사이 상대가 보낸 바이트를 받아 버퍼에 쌓는다(꺼내지는 않지만 쓸모없는 수신이고 세션 수명도 한 번 더 잡는다).
        // 걸린 수신이 없어도 HandleClose 가 소켓을 닫고 OnClosed 를 한 번 부르므로 종료 통지·수명은 그대로다
        // (세션은 그 닫기 일과 걸린 송신이 쥔 shared_ptr 이 풀릴 때 해제된다). NetworkTests CloseInsideHandlerDoesNotPostTheNextReceive.
        if (_closed.load(std::memory_order_acquire))
        {
            return;
        }
        DoRead();
    }

    void Session::DoWrite()
    {
        if (_socket == INVALID_SOCKET)
        {
            // 이미 닫혔다. 남은 버퍼는 소멸자가 계측에서 뺀다.
            _writing = false;
            return;
        }

        _writing = true;

        _sendOperation.ResetOverlapped();
        _sendOperation.keepAlive = shared_from_this();

        // 묶음이 ULONG 을 넘을 만큼 크면 나눠 건다(나머지는 부분 완료와 같은 길로 다시 건다).
        WSABUF buffer{};
        buffer.buf = reinterpret_cast<CHAR*>(_sending.data() + _sendOffset);
        buffer.len = static_cast<ULONG>(std::min<size_t>(_sending.size() - _sendOffset,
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

        // **부분 완료면 나머지를 다시 건다.** TCP 겹친 송신은 보통 버퍼 전체가 나간 뒤 완료되지만,
        // 그것은 보장이 아니다. 남은 바이트를 버리면 받는 쪽 프레임이 깨진다.
        _sendOffset += bytesTransferred;
        if (_sendOffset < _sending.size())
        {
            DoWrite();
            return;
        }

        SendStats::Instance().OnSent(_sendingFrames, _sending.size());
        TrafficStats::Instance().OnSent(_sending.size());
        {
            const std::lock_guard<std::mutex> lock(_pendingMutex);
            _queuedFrames -= _sendingFrames;
        }
        _sendingFrames = 0;
        _sendOffset = 0;

        // 비우되 용량은 남긴다(맞바꿔 다시 쓰므로 재할당이 없다). 한 번 크게 밀렸던 묶음의 용량까지 들고 있지는 않는다.
        // "= {}" 는 initializer_list 대입이라 용량이 남는다 -- 빈 vector 를 이동 대입해야 놓는다.
        if (_sending.capacity() > kKeptSendCapacity)
        {
            _sending = std::vector<byte>{};
        }
        else
        {
            _sending.clear();
        }

        // 그사이 쌓인 것을 한 번에. 없으면 _writing 을 내린다.
        StartNextBatch();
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
