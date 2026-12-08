#pragma once

#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Gen/Limit.h"

#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketHeader.h"
#include "Server/Core/Tests/SessionTestAccess.h"

// 서버 콘텐츠 테스트(GatewayTests·WorldTests·ZoneTests) 공용: 소켓 없는 진짜 Session 으로 "보낸" 패킷을 꺼내 본다.
// INVALID_SOCKET 으로 만들고 Start 하지 않으며 워커(IoWorker)도 띄우지 않으므로, SendPacket 은 프레임을 송신 적재(_pending)에
// 보낸 순서대로 이어 붙이기만 한다. 링크를 가짜로 바꾸지 않고 제품 송신 경로(Common::SendPlayerStream 등)를 그대로 지나게 하려는 것이다.
namespace TestSupport
{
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

    // 워커·처리기는 세션보다 오래 살아야 해서 이 객체를 세션을 쥐는 것들보다 먼저(위에) 둔다.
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
        // 시작하지 않은 세션도 첫 SendPacket 때 세션 shared_ptr 를 쥔 Flush 작업을 워커 IOCP 에 넣고, ~IoWorker 가 그것을 버릴 때야
        // 세션이 소멸한다. 세션이 IPacketHandler& 를 들고 있으므로 처리기를 워커보다 위에 두어 늦게 파괴되게 한다.
        NullPacketHandler _handler;
        Core::IoWorker _worker{0};
        Core::SessionId _lastId{0};

        std::mutex _mutex;
        std::unordered_map<Core::SessionId, size_t> _offsets;
    };
}
