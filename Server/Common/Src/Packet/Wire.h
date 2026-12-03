#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 패킷 구조체 <-> 바이트. **보내는 쪽과 받는 쪽을 같은 모양으로 둔다** -- 한쪽만 읽어도
// 다른 쪽이 어떻게 생겼는지 짐작이 된다.
//
//   ToBytes(packet)              구조체 -> 바이트
//   FromBytes(packet, payload)   바이트 -> 구조체
//
// **패킷은 모두 `SERIALIZE_FIELDS(a, b)` 로 필드를 적는다**(Core/Src/Packet/ByteTraits.h). 패킷은 읽고 쓰기만
// 하고, 값이 타당한지는 핸들러가 본다. 예외는 전송 계층의 봉투(RelayEnvelope.h)뿐인데, 봉투는 안쪽 패킷을
// 해석하지 않고 "남은 전부"로 들고 있어야 해서 받는 쪽 구조체가 Parse() 를 직접 가진다.
namespace Common
{
    // 패킷 구조체를 바이트로 만든다.
    template <Core::ByteWritable TPacket>
    [[nodiscard]] std::vector<byte> ToBytes(const TPacket& packet)
    {
        Core::ByteWriter writer;
        writer << packet;
        if (!writer.IsValid())
        {
            // 문자열·목록이 uint16 상한을 넘었다. 잘린 바이트를 보내느니 빈 본문으로 보내 받는 쪽 해석에서 걸리게 한다.
            LOG.Error(ELogCategory::General, "패킷 직렬화 실패(길이·개수 상한 초과)")
                .KV("PacketId", static_cast<uint16_t>(TPacket::kPacketId));
            return {};
        }
        return writer.TakeBuffer();
    }

    // 받은 바이트를 패킷 구조체로 읽는다. `ToBytes` 의 정확한 반대편이다.
    //
    // **여기가 검증의 유일한 자리다.** 와이어에는 타입 정보가 없어서 길이 필드를 믿고 읽어야
    // 하는데 그 값이 거짓일 수 있다 -- 잘린 프레임, 조작, 버전 불일치. false 를 돌려주면
    // 호출부(PacketDispatcher)가 로그만 남기고 버린다.
    //
    // 봉투(RelayEnvelope.h)만 자기 Parse() 를 쓰고, 나머지는 모두 SERIALIZE_FIELDS 로 읽는다.
    template <typename TPacket>
    concept SelfParsing = requires(TPacket& packet, const std::span<const byte> payload) {
        { packet.Parse(payload) } -> std::same_as<bool>;
    };

    template <typename TPacket>
    [[nodiscard]] bool FromBytes(TPacket& packet, const std::span<const byte> payload)
    {
        if constexpr (SelfParsing<TPacket>)
        {
            return packet.Parse(payload);
        }
        else
        {
            static_assert(Core::ByteReadable<TPacket>, "패킷은 SERIALIZE_FIELDS 로 필드를 적어야 한다");

            // 모자란 바이트, 거짓 개수는 여기서 실패한다(형식만 본다). 더 길게 온 것은 통과시킨다 --
            // 뒤에 붙은 건 이 빌드가 모르는 새 필드일 수 있다(구버전 서버가 신버전을 받는 경우).
            Core::ByteReader reader(payload);
            reader >> packet;
            return reader.IsValid();
        }
    }

    // ---- 보내기 ----
    //
    // **패킷 구조체 하나만 받는다.** id 는 `TPacket::kPacketId` 에서 나오므로 호출부가
    // id 와 본문을 따로 넘기다 어긋날 수가 없다.
    //
    template <typename TPacket>
    void SendPacket(const Core::Session::SPtr& session, const TPacket& packet)
    {
        session->SendPacket(TPacket::kPacketId, ToBytes(packet));
    }

    // 중계 봉투에 실어 보낸다. 겉봉투 id(홉)와 안쪽 패킷(내용물)이 따로라 둘 다 받는다.
    //
    // 예전에는 이 세 줄이 Zone/World 여러 곳에 흩어져 있었다:
    //   session->SendPacket(PacketId::Z2WRelay,
    //       Common::WrapRelay(clientSessionId, static_cast<uint16_t>(inner), ToBytes(packet)));
    template <typename TPacket>
    void SendRelay(const Core::Session::SPtr& session, const PacketId outerPacketId,
                   const uint64_t clientSessionId, const TPacket& packet)
    {
        session->SendPacket(outerPacketId,
                            WrapRelay(clientSessionId, static_cast<uint16_t>(TPacket::kPacketId),
                                      ToBytes(packet)));
    }

    // 안쪽이 이미 바이트인 경우(중계 그대로 넘기기, 브로드캐스트 등). 구조체를 안 거치므로
    // 안쪽 id 를 직접 받는다 -- 위 오버로드와 달리 `kPacketId` 로 유도할 것이 없다.
    inline void SendRelay(const Core::Session::SPtr& session, const PacketId outerPacketId,
                          const uint64_t clientSessionId, const PacketId innerPacketId,
                          const std::span<const byte> innerPayload)
    {
        session->SendPacket(outerPacketId,
                            WrapRelay(clientSessionId, static_cast<uint16_t>(innerPacketId), innerPayload));
    }

    // 사람 단위 봉투(W2ZPlayerStream / Z2WPlayerStream)에 실어 보낸다. 누구 것인지(playerId)와 어느 접속인지
    // (clientSessionId)는 봉투에 싣고, 패킷 구조체에는 그 값이 없다.
    template <typename TPacket>
    void SendPlayerStream(const Core::Session::SPtr& session, const PacketId outerPacketId,
                          const PlayerId playerId, const uint64_t clientSessionId, const TPacket& packet)
    {
        session->SendPacket(outerPacketId,
                            WrapPlayerStream(playerId.Value(), clientSessionId,
                                             static_cast<uint16_t>(TPacket::kPacketId), ToBytes(packet)));
    }

    // 안쪽이 이미 바이트인 경우(클라이언트 원본을 다시 넣기, 되돌리기).
    inline void SendPlayerStream(const Core::Session::SPtr& session, const PacketId outerPacketId,
                                 const PlayerId playerId, const uint64_t clientSessionId,
                                 const PacketId innerPacketId, const std::span<const byte> innerPayload)
    {
        session->SendPacket(outerPacketId,
                            WrapPlayerStream(playerId.Value(), clientSessionId,
                                             static_cast<uint16_t>(innerPacketId), innerPayload));
    }

    // 보내는 방향을 컴파일 타임에 검증한다.
    //
    // 번호 대역이 1000 단위로 잘려 있어서 id 값 하나로 방향이 나온다. 그래서 "이 함수로
    // 보낼 수 있는 패킷인가"를 **빌드가 막아준다** -- 패킷 이름 규칙이 지키면 좋은 것에서
    // 안 지키면 빌드가 안 되는 것이 된다.
    template <typename TPacket, EPacketDirection... TAllowed>
    constexpr void AssertDirection()
    {
        constexpr auto kDirection = DirectionOf(TPacket::kPacketId);
        static_assert(((kDirection == TAllowed) || ...),
                      "이 함수로 보낼 수 없는 방향의 패킷이다 (PacketId.h 의 방향 대역)");
    }
}
