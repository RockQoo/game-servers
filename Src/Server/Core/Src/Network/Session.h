#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/IoOperation.h"
#include "Server/Core/Src/Packet/PacketBuffer.h"

namespace Core
{
    class IPacketHandler;
    class IoWorker;

    // TCP 연결 하나. **소켓을 만지는 모든 코드는 이 세션이 묶인 I/O 워커 스레드에서만 돈다**
    // (IoWorker 주석). SendPacket()은 어느 스레드에서든(특히 레인 스레드에서) 부를 수 있다.
    //
    // 송신(적재는 누구나, 송신은 워커): SendPacket 은 잠금 안에서 프레임을 _pending 에 이어 붙이기만
    // 한다. Flush 가 아직 안 걸려 있을 때만 워커에 Flush 를 하나 넣는다(묶음마다 한 번, 프레임마다가
    // 아니다). 워커는 _pending 을 _sending 과 맞바꿔 쌓인 것 전부를 WSASend 한 번에 보내고, 그 완료에서
    // 그사이 쌓인 것을 또 한 번에 보낸다. 잠금 안에서 붙이므로 부른 순서 = 도착 순서다.
    //
    // shared_ptr(enable_shared_from_this)로만 소유된다. 수신·송신 작업을 걸 때 자기 shared_ptr 을
    // 작업에 붙잡아 두므로(SessionOperation::keepAlive), 커널이 OVERLAPPED 를 들고 있는 동안 세션이
    // 해제되지 않는다.
    class Session final : public std::enable_shared_from_this<Session>
    {
        // 테스트가 송신 적재(_pending)·닫힘 표시·받기 버퍼에 쌓인 바이트를 읽고, 받은 바이트를 제품 수신 경로(OnRecv)에 넣는다.
        // 정의는 테스트 쪽(Src/Server/Core/Tests/SessionTestAccess.h)에만 있고 제품 코드는 쓰지 않는다.
        friend class SessionTestAccess;

    public:
        // 이 타입은 shared_ptr로만 소유된다(위 주석). 그래서 별칭이 규약을 이름에 드러낸다.
        // **전방 선언만으로는 쓸 수 없다** -- 멤버 별칭이라 이 헤더를 include해야 한다.
        using SPtr = std::shared_ptr<Session>;

        // socket 은 이미 연결됐고 worker 의 완료 포트에 연결된 상태여야 한다(Listener/Connector 가 한다).
        // 소유권이 세션으로 넘어온다. limits 는 이 연결의 받기·보내기 본문 상한이다(Listener/Connector 에 등록한 값).
        Session(IoWorker& worker, SOCKET socket, const SessionId id, IPacketHandler& handler,
                std::string remoteAddress, const PacketLimits limits);
        ~Session();

        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        void Start();
        void Close();

        // [헤더 + 페이로드] 프레임을 만들어 비동기 전송 큐에 넣는다. 스레드 세이프하다.
        // 본문이 보내기 상한(PacketLimits::maxSendBody)을 넘으면 보내지 않고 Error 로그만 남긴다(연결은 산다).
        void SendPacket(const uint16_t packetId, const std::span<const byte> payload);

        // **이미 프레임으로 만들어진 바이트를 그대로 큐에 넣는다.** 프레임 여러 개를 이어
        // 붙인 덩어리여도 된다 -- 받는 쪽은 스트림에서 헤더를 읽어 자르므로 한 번에 왔든
        // 나눠 왔든 같다.
        //
        // 송신은 어차피 묶여 나가므로, SendPacket 을 여러 번 부르는 것과의 차이는 잠금을 한 번만
        // 잡는 정도다. 계측(SendStats)은 이것을 한 장으로 센다.
        //
        // 덩어리가 프레임 경계에 맞지 않거나 본문 하나라도 보내기 상한을 넘으면 **덩어리째 보내지 않고** Error 로그를 남긴다
        // -- 한 바이트라도 어긋난 채 나가면 받는 쪽 스트림 전체가 깨진다. 만드는 쪽이 같은 상한으로 BuildFrame 했으면 오지 않는 길이다.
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

        // 이 연결의 본문 상한. 생성 때 정해지고 바뀌지 않아 어느 스레드에서 읽어도 된다.
        [[nodiscard]] const PacketLimits& Limits() const noexcept { return _limits; }

        // 이 연결에서 **처음 부를 때만 true**, 그 뒤로는 false. 처리기가 "연결마다 첫 패킷에 한 번" 할 일을 패킷마다 공유 표를 찾지 않고
        // 가르는 데 쓴다(예: Gateway 의 접속 직후 첫 패킷 대기 표 빼기, 2차 리뷰 C1-06). 패킷 내용과 상관없는 표시라 콘텐츠를 모른다.
        // 어느 스레드에서 불러도 된다. 두 번째부터는 원자값 읽기 하나로 끝난다(쓰기·잠금 없음).
        [[nodiscard]] bool TryMarkFirstPacket() noexcept
        {
            return !_firstPacketMarked.load(std::memory_order_relaxed) &&
                   !_firstPacketMarked.exchange(true, std::memory_order_relaxed);
        }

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
        void Enqueue(std::span<const byte> frames);
        void Flush();
        void StartNextBatch();
        void DoWrite();
        void OnSent(DWORD bytesTransferred, DWORD error);
        void HandleClose(const std::error_code& ec);

        IoWorker& _worker;

        // I/O 워커 스레드에서만 읽고 쓴다. 닫으면 INVALID_SOCKET.
        SOCKET _socket;

        const SessionId _id;
        IPacketHandler& _handler;
        const std::string _remoteAddress;
        const PacketLimits _limits;   // _packetBuffer 보다 먼저 선언한다(그 초기화가 이 값을 쓴다)

        static constexpr size_t kReceiveBufferSize = PacketBuffer::kMaxChunkBytes;   // 받기 버퍼가 큰 프레임 여유분을 이 크기로 잡는다
        std::array<byte, kReceiveBufferSize> _receiveBuffer{};
        PacketBuffer _packetBuffer{_limits.maxReceiveBody};
        SessionOperation _recvOperation{*this, &Session::OnRecv};

        // _pendingMutex 가 아래 넷을 지킨다(적재는 어느 스레드에서나).
        std::mutex _pendingMutex;
        std::vector<byte> _pending;   // SendPacket 이 이어 붙이는 곳
        size_t _pendingFrames{0};     // _pending 안의 적재 수(SendPacket·SendFrames 한 번 = 1, 계측용)
        size_t _queuedFrames{0};      // 아직 다 나가지 않은 적재 수(_pending + _sending, 계측용)
        bool _flushPosted{false};     // 워커에 Flush 가 들어가 있다

        // 아래 넷은 I/O 워커 스레드에서만 만진다. 송신은 한 번에 하나만 건다.
        std::vector<byte> _sending;   // 보내는 중인 묶음. 다 나가면 비우고 _pending 과 맞바꾼다(용량은 남아 재할당 없음)
        size_t _sendingFrames{0};
        size_t _sendOffset{0};        // _sending 중 이미 나간 바이트. 부분 완료면 나머지를 다시 건다
        bool _writing{false};
        SessionOperation _sendOperation{*this, &Session::OnSent};

        // **닫기로 했다 = 더 보내지도 받지도 않는다.** Close()(또는 끊김)가 세운다. 보내기는 적재를 받지 않고,
        // 받기는 OnRecv 가 세 자리에서 본다: 받은 바이트를 Append 하지 않고 버리기(맨 앞), 같은 조각의 남은 프레임을
        // 꺼내지 않기(꺼내기 루프 조건), 다음 수신을 걸지 않기(끝). 반쯤 닫기 같은 다른 뜻으로 세우면 수신까지 끊긴다.
        std::atomic<bool> _closed{false};

        // **종료 통지(OnClosed)를 이미 했는가.** _closed 와 따로 둔다 -- _closed 는 "더 보내지도 받지도
        // 않는다"는 표시라 Close() 가 먼저 세우는데, 그것으로 통지까지 막으면 서버가 직접 끊은
        // 세션은 OnClosed 가 영영 불리지 않아 SessionManager 같은 표에 남는다.
        std::atomic<bool> _closeNotified{false};

        // TryMarkFirstPacket 이 처음 불렸는가. 한 번 서면 내려가지 않는다.
        std::atomic<bool> _firstPacketMarked{false};
    };
}
