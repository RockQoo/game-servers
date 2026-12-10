#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/IoOperation.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"

namespace Core
{
    class IPacketHandler;
    class IoWorker;

    // TCP 연결 하나. 소켓을 만지는 코드는 이 세션이 묶인 I/O 워커 스레드에서만 돈다.
    // SendPacket 은 어느 스레드에서든 부를 수 있다: 잠금 안에서 _pending 에 붙이고 워커가 묶음째
    // WSASend 한다(잠금 안에서 붙이므로 부른 순서 = 도착 순서).
    // shared_ptr 로만 소유된다. 걸린 작업이 keepAlive 로 세션을 붙잡아 커널이 OVERLAPPED 를 든 동안 해제되지 않는다.
    class Session final : public std::enable_shared_from_this<Session>
    {
        // 정의는 테스트 쪽(Src/Server/Core/Tests/SessionTestAccess.h)에만 있다.
        friend class SessionTestAccess;

    public:
        // 멤버 별칭이라 전방 선언만으로는 못 쓴다(이 헤더를 include).
        using SPtr = std::shared_ptr<Session>;
        using WPtr = std::weak_ptr<Session>;

        // 전제: socket 은 연결됐고 worker 의 완료 포트에 붙어 있다(Listener/Connector 가 한다). 소유권이 넘어온다.
        Session(IoWorker& worker, SOCKET socket, const SessionId id, IPacketHandler& handler,
                std::string remoteAddress, const PacketLimits limits);
        ~Session();

        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        void Start();
        void Close();

        // 어느 스레드에서든 부를 수 있다. 본문이 maxSendBody 를 넘으면 보내지 않고 Error 로그(연결은 산다).
        // 보내기 대기열에 넣었으면 true. 닫힌 세션이거나 너무 크면 false(넣었어도 상대에게 닿는다는 뜻은 아니다).
        bool SendPacket(const uint16_t packetId, const std::span<const byte> payload);

        // 이미 만든 프레임(여러 개 이어 붙인 덩어리도 됨)을 그대로 넣는다. 계측(SendStats)은 한 장으로 센다.
        // 프레임 경계가 안 맞거나 본문 하나라도 상한을 넘으면 덩어리째 버린다: 어긋난 채 나가면 받는 쪽 스트림 전체가 깨진다.
        void SendFrames(std::span<const byte> frames);

        // Core 는 콘텐츠 enum 을 모르므로 구체 타입 대신 scoped enum 이면 무엇이든 받는다.
        template <typename TPacketId> requires std::is_enum_v<TPacketId>
        bool SendPacket(const TPacketId packetId, const std::span<const byte> payload)
        {
            return SendPacket(static_cast<uint16_t>(packetId), payload);
        }

        [[nodiscard]] SessionId Id() const noexcept { return _id; }

        // 바뀌지 않아 어느 스레드에서 읽어도 된다.
        [[nodiscard]] const std::string& RemoteAddress() const noexcept { return _remoteAddress; }

        // 바뀌지 않아 어느 스레드에서 읽어도 된다.
        [[nodiscard]] const PacketLimits& Limits() const noexcept { return _limits; }

        // 연결에서 처음 부를 때만 true. "연결마다 첫 패킷에 한 번" 할 일을 공유 표 없이 가른다(Gateway 첫 패킷 대기 표).
        // 어느 스레드에서든 부를 수 있다. 앞의 load 는 두 번째부터 쓰기 없이 끝내려는 것이다.
        [[nodiscard]] bool TryMarkFirstPacket() noexcept
        {
            return !_firstPacketMarked.load(std::memory_order_relaxed) &&
                   !_firstPacketMarked.exchange(true, std::memory_order_relaxed);
        }

    private:
        struct SessionOperation final : IoOperation
        {
            using Handler = void (Session::*)(DWORD bytesTransferred, DWORD error);

            SessionOperation(Session& owner, const Handler onComplete) : session(owner), handler(onComplete) {}

            void Complete(const DWORD bytesTransferred, const DWORD error) override
            {
                // 먼저 꺼낸다: 핸들러가 같은 작업을 다시 걸면 keepAlive 가 다시 채워지고, 그동안 이 지역 변수가 세션을 살려 둔다.
                const SPtr self = std::move(keepAlive);
                (session.*handler)(bytesTransferred, error);
            }

            void Discard() override { keepAlive.reset(); }

            Session& session;
            const Handler handler;
            SPtr keepAlive;
        };

        void DoRead();
        void OnRecv(DWORD bytesTransferred, DWORD error);
        void Enqueue(std::span<const byte> frames);
        void Flush();
        void StartNextBatch();
        void DoWrite();
        void OnSent(DWORD bytesTransferred, DWORD error);
        void HandleClose(const std::error_code& ec);

        IoWorker& _worker;

        SOCKET _socket;   // I/O 워커 스레드에서만

        const SessionId _id;
        IPacketHandler& _handler;
        const std::string _remoteAddress;
        const PacketLimits _limits;   // _packetBuffer 보다 먼저 선언한다(그 초기화가 이 값을 쓴다)

        static constexpr size_t kReceiveBufferSize = PacketBuffer::kMaxChunkBytes;   // PacketBuffer 의 여유분 계산이 이 크기를 전제한다
        std::array<byte, kReceiveBufferSize> _receiveBuffer{};
        PacketBuffer _packetBuffer{_limits.maxReceiveBody};
        SessionOperation _recvOperation{*this, &Session::OnRecv};

        // _pendingMutex 가 아래 넷을 지킨다.
        std::mutex _pendingMutex;
        std::vector<byte> _pending;
        size_t _pendingFrames{0};     // 계측용(SendPacket·SendFrames 한 번 = 1)
        size_t _queuedFrames{0};      // 계측용(_pending + _sending)
        bool _flushPosted{false};

        // 아래 넷은 I/O 워커 스레드에서만. 송신은 한 번에 하나만 건다.
        std::vector<byte> _sending;   // _pending 과 맞바꿔 쓴다(용량이 남아 재할당 없음)
        size_t _sendingFrames{0};
        size_t _sendOffset{0};        // 부분 완료면 나머지를 다시 건다
        bool _writing{false};
        SessionOperation _sendOperation{*this, &Session::OnSent};

        // 닫기로 했다 = 더 보내지도 받지도 않는다. OnRecv 가 Append·남은 프레임 꺼내기·다음 수신 세 자리에서 본다.
        // 반쯤 닫기 같은 다른 뜻으로 세우면 수신까지 끊긴다.
        std::atomic<bool> _closed{false};

        // _closed 와 따로 둔다: Close() 가 _closed 를 먼저 세우므로 그것으로 통지까지 막으면
        // 서버가 직접 끊은 세션은 OnClosed 가 안 불려 SessionManager 같은 표에 남는다.
        std::atomic<bool> _closeNotified{false};

        std::atomic<bool> _firstPacketMarked{false};
    };

    // OnClosed 의 이유가 이 프로세스의 Close()(Service::Stop 포함)면 true, 상대가 끊었거나 소켓 오류면 false.
    // 스스로 내리는 종료를 Warning 으로 남기지 않으려고 쓴다.
    [[nodiscard]] bool IsClosedLocally(const std::error_code& reason) noexcept;
}
