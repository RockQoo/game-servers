#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 패킷은 모두 SERIALIZE_FIELDS 로 읽고 쓰기만 하고, 값이 타당한지는 핸들러가 본다.
// 예외는 봉투(RelayEnvelope.h)뿐: 안쪽을 "남은 전부"로 들어야 해서 받는 쪽 구조체가 TryParse() 를 가진다.
namespace Common
{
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

    // 형식 검증의 유일한 자리다(길이 필드가 거짓일 수 있다: 잘린 프레임·조작·버전 불일치). false 면 PacketDispatcher 가 로그 후 버린다.
    template <typename TPacket>
    concept SelfParsing = requires(TPacket& packet, const std::span<const byte> payloadBytes) {
        { packet.TryParse(payloadBytes) } -> std::same_as<bool>;
    };

    // 함정: 봉투의 TryParse 이름이 concept 과 어긋나면 컴파일 오류 없이 SERIALIZE_FIELDS 길로 읽힌다.
    static_assert(SelfParsing<W2GRelay> && SelfParsing<W2ZRelay> && SelfParsing<Z2WRelay>
                  && SelfParsing<W2ZPlayerStream> && SelfParsing<Z2WPlayerStream> && SelfParsing<W2GClientBundle>);

    template <typename TPacket>
    [[nodiscard]] bool TryFromBytes(TPacket& packet, const std::span<const byte> payloadBytes)
    {
        if constexpr (SelfParsing<TPacket>)
        {
            return packet.TryParse(payloadBytes);
        }
        else
        {
            static_assert(Core::ByteReadable<TPacket>, "패킷은 SERIALIZE_FIELDS 로 필드를 적어야 한다");

            // 더 길게 온 것은 통과시킨다: 뒤에 붙은 건 이 빌드가 모르는 새 필드일 수 있다.
            Core::ByteReader reader(payloadBytes);
            reader >> packet;
            return reader.IsValid();
        }
    }

    // id 를 TPacket::kPacketId 에서 꺼내므로 호출부가 id 와 본문을 어긋나게 넘길 수 없다.
    template <typename TPacket>
    bool TrySendPacket(const Core::Session::SPtr& session, const TPacket& packet)
    {
        return session->TrySendPacket(TPacket::kPacketId, ToBytes(packet));
    }

    // Gateway -> World(RelayEnvelope.h PrependClientSession).
    template <typename TPacket>
    void SendForClient(const Core::Session::SPtr& worldSession, const uint64_t clientSessionId, const TPacket& packet)
    {
        worldSession->TrySendPacket(TPacket::kPacketId, PrependClientSession(clientSessionId, ToBytes(packet)));
    }

    // 안쪽이 이미 바이트인 경우(중계 그대로 넘기기, 브로드캐스트 등).
    inline void SendRelay(const Core::Session::SPtr& session, const PacketId outerPacketId,
                          const uint64_t clientSessionId, const PacketId innerPacketId,
                          const std::span<const byte> innerPayloadBytes)
    {
        session->TrySendPacket(outerPacketId,
                               WrapRelay(clientSessionId, static_cast<uint16_t>(innerPacketId), innerPayloadBytes));
    }

    template <typename TPacket>
    void SendRelay(const Core::Session::SPtr& session, const PacketId outerPacketId,
                   const uint64_t clientSessionId, const TPacket& packet)
    {
        SendRelay(session, outerPacketId, clientSessionId, TPacket::kPacketId, ToBytes(packet));
    }

    // playerId·clientSessionId 는 봉투에만 싣고 패킷 구조체에는 없다. 안쪽이 이미 바이트인 경우(클라이언트 원본을 다시 넣기, 되돌리기).
    inline void SendPlayerStream(const Core::Session::SPtr& session, const PacketId outerPacketId,
                                 const PlayerId playerId, const uint64_t clientSessionId,
                                 const PacketId innerPacketId, const std::span<const byte> innerPayloadBytes)
    {
        session->TrySendPacket(outerPacketId,
                               WrapPlayerStream(playerId.Value(), clientSessionId,
                                                static_cast<uint16_t>(innerPacketId), innerPayloadBytes));
    }

    template <typename TPacket>
    void SendPlayerStream(const Core::Session::SPtr& session, const PacketId outerPacketId,
                          const PlayerId playerId, const uint64_t clientSessionId, const TPacket& packet)
    {
        SendPlayerStream(session, outerPacketId, playerId, clientSessionId, TPacket::kPacketId, ToBytes(packet));
    }

    // 보내는 방향을 컴파일 타임에 검증한다(id 대역 = 방향).
    template <typename TPacket, EPacketDirection... TAllowed>
    constexpr void AssertDirection()
    {
        constexpr auto kDirection = DirectionOf(TPacket::kPacketId);
        static_assert(((kDirection == TAllowed) || ...),
                      "이 함수로 보낼 수 없는 방향의 패킷이다 (PacketId.h 의 방향 대역)");
    }
}
