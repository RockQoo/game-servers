#pragma once

#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Gen/Limit.h"

#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

// 서버 콘텐츠 테스트(GatewayTests·WorldTests·ZoneTests) 공용: 소켓 없는 진짜 Session 을 만들고, 거기로 "보낸" 패킷을 꺼내 본다.
//
// 세션은 INVALID_SOCKET 으로 만들고 Start 하지 않는다. 워커(IoWorker)도 띄우지 않으므로 SendPacket 은 프레임을
// 세션의 송신 적재(_pending)에 이어 붙이기만 하고 아무 데도 나가지 않는다 -- 보낸 순서 그대로 남는다. 그 바이트를
// 읽어 [헤더 + 본문] 프레임으로 자른다. 존 링크·Gateway 링크·World 링크를 가짜로 바꾸지 않고 제품 코드가 쓰는
// 송신 경로(Common::SendPlayerStream 등)를 그대로 지나게 하려는 것이다.
namespace Core
{
    // Session 이 friend 로 연 자리(Session.h). 적재를 복사해 읽기만 하고 세션 상태는 건드리지 않는다.
    class SessionTestAccess
    {
    public:
        [[nodiscard]] static std::vector<byte> PendingBytes(Session& session)
        {
            const std::lock_guard lock(session._pendingMutex);
            return session._pending;
        }

        // Close()(또는 끊김)로 "더 보내지 않는다" 표시가 섰는가. 닫기 요청이 그 자리에서 났는지 볼 때 쓴다.
        [[nodiscard]] static bool IsClosed(const Session& session)
        {
            return session._closed.load(std::memory_order_acquire);
        }

        // 소켓에서 bytes 를 한 번에 받은 것처럼 제품 수신 경로(OnRecv: 받기 버퍼 → PacketBuffer → TryExtract 루프 → 처리기)에 넣는다.
        // 그 세션이 묶인 워커 스레드에서 불러야 한다(제품에서 OnRecv 가 도는 자리). 소켓이 없어 다음 수신은 걸리지 않는다.
        static void Receive(Session& session, const std::span<const byte> bytes)
        {
            if (bytes.size() > session._receiveBuffer.size())
            {
                throw std::invalid_argument("수신 한 번은 받기 버퍼 크기까지다");
            }
            std::ranges::copy(bytes, session._receiveBuffer.begin());
            session.OnRecv(static_cast<DWORD>(bytes.size()), 0);
        }
    };
}

namespace TestSupport
{
    // 보낸 프레임 하나.
    struct SentFrame
    {
        PacketId packetId{};
        std::vector<byte> payload;
    };

    // 아무것도 받지 않는 처리기. 시작하지 않은 세션은 이것을 부르지 않는다.
    class NullPacketHandler final : public Core::IPacketHandler
    {
    public:
        void OnSessionOpened(const Core::Session::SPtr&) override {}
        void OnPacket(const Core::Session::SPtr&, const Core::PacketHeader&, const std::span<const byte>) override {}
        void OnClosed(const Core::Session::SPtr&, const std::error_code&) override {}
    };

    // 세션을 만들고, 세션마다 "지난번에 꺼낸 뒤 새로 보낸 것"을 돌려준다.
    // 워커·처리기는 세션보다 오래 살아야 해서 이 객체를 세션을 쥐는 것들보다 먼저(위에) 둔다(안쪽 멤버 순서는 아래 주석).
    class SessionTap
    {
    public:
        // maxSendBody 는 보내기 상한 경계를 보는 테스트만 줄인다(기본 = 링크 상한).
        [[nodiscard]] Core::Session::SPtr Make(const uint32_t maxSendBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes))
        {
            return std::make_shared<Core::Session>(_worker, INVALID_SOCKET, ++_lastId, _handler, std::string{},
                                                   Core::PacketLimits{.maxReceiveBody = static_cast<uint32_t>(Common::kMaxFrameBodyBytes),
                                                                    .maxSendBody = maxSendBody});
        }

        // 지난번 Take 뒤로 그 세션에 보낸 프레임 전부(보낸 순서).
        [[nodiscard]] std::vector<SentFrame> Take(const Core::Session::SPtr& session)
        {
            const auto bytes = Core::SessionTestAccess::PendingBytes(*session);
            const std::lock_guard lock(_mutex);
            auto& offset = _offsets[session->Id()];

            std::vector<SentFrame> frames;
            while (offset + Core::PacketHeader::HeaderSize() <= bytes.size())
            {
                Core::PacketHeader header{};
                std::memcpy(&header, bytes.data() + offset, Core::PacketHeader::HeaderSize());
                const auto begin = offset + Core::PacketHeader::HeaderSize();
                if (begin + header.bodySize > bytes.size())
                {
                    break;
                }
                frames.push_back(SentFrame{
                    .packetId = static_cast<PacketId>(header.id),
                    .payload = std::vector<byte>(bytes.begin() + static_cast<std::ptrdiff_t>(begin),
                                                 bytes.begin() + static_cast<std::ptrdiff_t>(begin + header.bodySize)),
                });
                offset = begin + header.bodySize;
            }
            return frames;
        }

    private:
        // 선언 순서 = 파괴의 역순이다. 시작하지 않은 세션도 첫 SendPacket 때 Flush 작업(세션 shared_ptr 를 쥠)을 워커의
        // IOCP 에 넣고, 그 작업은 ~IoWorker 가 비울 때야 버려져 마지막 참조가 풀린다 -- 세션은 ~IoWorker 안에서 소멸한다.
        // 세션이 IPacketHandler& 를 들고 있으므로 처리기를 워커보다 먼저(위에) 두어 워커보다 늦게 파괴되게 한다.
        NullPacketHandler _handler;
        Core::IoWorker _worker{0};
        Core::SessionId _lastId{0};

        std::mutex _mutex;
        std::unordered_map<Core::SessionId, size_t> _offsets;
    };
}
