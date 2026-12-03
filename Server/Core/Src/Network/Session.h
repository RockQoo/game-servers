#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/IoOperation.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"

namespace Core
{
    class IPacketHandler;
    class IoWorker;

    // TCP 연결 하나. **소켓을 만지는 모든 코드는 이 세션이 묶인 I/O 워커 스레드에서만 돈다**
    // (IoWorker 주석). 그래서 I/O 스레드가 읽는 중에도 어느 스레드에서든(특히 레인 스레드에서)
    // SendPacket()을 부를 수 있다 -- 큐에 넣는 일 자체를 워커로 넘기기 때문이다.
    //
    // shared_ptr(enable_shared_from_this)로만 소유된다. 수신·송신 작업을 걸 때 자기 shared_ptr 을
    // 작업에 붙잡아 두므로(SessionOperation::keepAlive), 커널이 OVERLAPPED 를 들고 있는 동안 세션이
    // 해제되지 않는다.
    class Session final : public std::enable_shared_from_this<Session>
    {
    public:
        // 이 타입은 shared_ptr로만 소유된다(위 주석). 그래서 별칭이 규약을 이름에 드러낸다.
        // **전방 선언만으로는 쓸 수 없다** -- 멤버 별칭이라 이 헤더를 include해야 한다.
        using SPtr = std::shared_ptr<Session>;

        // socket 은 이미 연결됐고 worker 의 완료 포트에 연결된 상태여야 한다(Listener/Connector 가 한다).
        // 소유권이 세션으로 넘어온다.
        Session(IoWorker& worker, SOCKET socket, const SessionId id, IPacketHandler& handler,
                std::string remoteAddress);
        ~Session();

        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        void Start();
        void Close();

        // [헤더 + 페이로드] 프레임을 만들어 비동기 전송 큐에 넣는다. 스레드 세이프하다.
        void SendPacket(const uint16_t packetId, const std::span<const byte> payload);

        // **이미 프레임으로 만들어진 바이트를 그대로 큐에 넣는다.** 프레임 여러 개를 이어
        // 붙인 덩어리여도 된다 -- 받는 쪽은 스트림에서 헤더를 읽어 자르므로 한 번에 왔든
        // 나눠 왔든 같다.
        //
        // 같은 소켓으로 수백 통을 보내야 할 때(존의 팬아웃) SendPacket 을 그만큼 부르면
        // 큐 항목과 송신 호출이 그 수만큼 생긴다. 미리 이어 붙여 한 번에 넣으면 둘 다
        // 하나로 줄어든다.
        void SendFrames(std::span<const byte> frames);

        // 패킷 id enum을 그대로 받는 오버로드. 호출부마다 static_cast<uint16_t>를 쓰던 것을
        // 없애려고 둔다 -- Core는 어떤 enum인지 알 필요가 없으므로(콘텐츠를 모르는 라이브러리)
        // 구체 타입 대신 "scoped enum이면 무엇이든"으로 제약만 건다.
        template <typename TPacketId> requires std::is_enum_v<TPacketId>
        void SendPacket(const TPacketId packetId, const std::span<const byte> payload)
        {
            SendPacket(static_cast<uint16_t>(packetId), payload);
        }

        [[nodiscard]] SessionId Id() const noexcept { return _id; }

        // 연결될 때 한 번 정해지고 바뀌지 않아 어느 스레드에서 읽어도 된다.
        [[nodiscard]] const std::string& RemoteAddress() const noexcept { return _remoteAddress; }

    private:
        // 세션 멤버로 두는 겹친 작업(수신 하나, 송신 하나). 걸 때 keepAlive 에 세션을 붙잡고, 완료되면 놓는다.
        struct SessionOperation final : IoOperation
        {
            using Handler = void (Session::*)(DWORD bytesTransferred, DWORD error);

            SessionOperation(Session& owner, const Handler onComplete) : session(owner), handler(onComplete) {}

            void Complete(const DWORD bytesTransferred, const DWORD error) override
            {
                // **먼저 꺼낸다.** 핸들러 안에서 같은 작업을 다시 걸면(다음 수신) keepAlive 가 다시 채워지고,
                // 꺼내 둔 이 지역 변수가 그동안 세션을 살려 둔다.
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
        void Enqueue(std::vector<byte> frame);
        void DoWrite();
        void OnSent(DWORD bytesTransferred, DWORD error);
        void HandleClose(const std::error_code& ec);

        IoWorker& _worker;

        // I/O 워커 스레드에서만 읽고 쓴다. 닫으면 INVALID_SOCKET.
        SOCKET _socket;

        const SessionId _id;
        IPacketHandler& _handler;
        const std::string _remoteAddress;

        static constexpr size_t kReceiveBufferSize = 4096;
        std::array<byte, kReceiveBufferSize> _receiveBuffer{};
        PacketBuffer _packetBuffer;
        SessionOperation _recvOperation{*this, &Session::OnRecv};

        // 아래 넷은 I/O 워커 스레드에서만 만진다. 송신은 한 번에 하나만 건다(_sendQueue.front()).
        std::deque<std::vector<byte>> _sendQueue;
        size_t _sendOffset{0};   // front() 중 이미 나간 바이트. 부분 완료면 나머지를 다시 건다
        bool _writing{false};
        SessionOperation _sendOperation{*this, &Session::OnSent};

        std::atomic<bool> _closed{false};

        // **종료 통지(OnClosed)를 이미 했는가.** _closed 와 따로 둔다 -- _closed 는 "더 보내지
        // 않는다"는 표시라 Close() 가 먼저 세우는데, 그것으로 통지까지 막으면 서버가 직접 끊은
        // 세션은 OnClosed 가 영영 불리지 않아 SessionManager 같은 표에 남는다.
        std::atomic<bool> _closeNotified{false};
    };
}
