#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 전송 계층. 봉투 뒤의 안쪽 패킷은 길이 없이 "남은 전부"다(프레임 헤더에 길이가 이미 있다).
// 중계 서버는 안쪽을 해석·복사하지 않고 clientSessionId 만 보고 넘긴다(링크 하나로 여러 플레이어를 다중화).
namespace Common
{
    struct RelayEnvelope
    {
        uint64_t clientSessionId{};
        uint16_t innerPacketId{};

        SERIALIZE_FIELDS(clientSessionId, innerPacketId)
    };

    // 콘텐츠 예산은 kMaxFrameBodyBytes 보다 이만큼 작다(ContentLimit.h 가 전제). 필드가 바뀌면 콘텐츠 예산도 바뀐다.
    inline constexpr size_t kRelayEnvelopeBytes = sizeof(uint64_t) + sizeof(uint16_t);

    // innerPayload 는 인자로 받은 버퍼의 subspan 이다 -- 그 버퍼보다 오래 들고 있으면 안 된다.
    struct RelayView
    {
        RelayEnvelope envelope{};
        std::span<const byte> innerPayload;
    };

    [[nodiscard]] inline std::vector<byte> WrapRelay(const uint64_t clientSessionId,
                                                     const uint16_t innerPacketId,
                                                     const std::span<const byte> innerPayload)
    {
        Core::ByteWriter writer;
        writer.Reserve(kRelayEnvelopeBytes + innerPayload.size());
        writer << RelayEnvelope{.clientSessionId = clientSessionId, .innerPacketId = innerPacketId};
        writer.WriteRaw(innerPayload);
        return writer.TakeBuffer();
    }

    [[nodiscard]] inline std::optional<RelayView> UnwrapRelay(const std::span<const byte> payload)
    {
        RelayView view;
        Core::ByteReader reader(payload);
        reader >> view.envelope;
        view.innerPayload = reader.ReadRemaining();
        if (!reader.IsValid())
        {
            return std::nullopt;
        }
        return view;
    }

    // id 마다 구조체 하나: kPacketId 가 하나여야 Register(this, &X::Handle) 한 형태로 등록된다.
    // innerPayload·raw 는 수신 버퍼의 subspan 이다 -- 핸들러 밖으로 들고 나가면 안 된다.
    template <PacketId TPacketId>
    struct RelayPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        RelayEnvelope envelope{};
        std::span<const byte> innerPayload;
        std::span<const byte> raw;           // 봉투째 다음 홉으로 넘길 때 다시 WrapRelay 하는 할당을 피한다

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            const auto view = UnwrapRelay(payload);
            if (!view)
            {
                return false;
            }

            envelope = view->envelope;
            innerPayload = view->innerPayload;
            raw = payload;
            return true;
        }
    };

    // World <-> Zone 사람 단위 봉투. playerId 로 받는 쪽이 BASIC 레인을 고른다(받는 쪽에 세션 -> playerId 표가 필요 없다).
    // clientSessionId 는 재접속하면 바뀌므로 끊긴 접속의 늦은 메시지를 새 접속 것으로 받지 않게 비교한다.
    // Gateway 홉은 로그인 전에도 오가 playerId 를 모르므로 RelayEnvelope 을 쓴다.
    struct PlayerStreamEnvelope
    {
        int64_t playerId{};
        uint64_t clientSessionId{};
        uint16_t innerPacketId{};

        SERIALIZE_FIELDS(playerId, clientSessionId, innerPacketId)
    };

    // Gateway 가 기동 때 클라이언트 받기 상한 + 이 값 ≤ 서버 링크 상한을 본다(GatewayConfig.cpp kLargestEnvelope)
    // -- 클라이언트 원본을 이보다 큰 봉투로 싸는 길을 만들면 그 검사도 고친다.
    inline constexpr size_t kPlayerStreamEnvelopeBytes = sizeof(int64_t) + kRelayEnvelopeBytes;

    [[nodiscard]] inline std::vector<byte> WrapPlayerStream(const int64_t playerId,
                                                            const uint64_t clientSessionId,
                                                            const uint16_t innerPacketId,
                                                            const std::span<const byte> innerPayload)
    {
        Core::ByteWriter writer;
        writer.Reserve(kPlayerStreamEnvelopeBytes + innerPayload.size());
        writer << PlayerStreamEnvelope{
            .playerId = playerId,
            .clientSessionId = clientSessionId,
            .innerPacketId = innerPacketId,
        };
        writer.WriteRaw(innerPayload);
        return writer.TakeBuffer();
    }

    template <PacketId TPacketId>
    struct PlayerStreamPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        PlayerStreamEnvelope envelope{};

        // 수신 버퍼의 subspan 이다 -- 핸들러 밖으로 들고 나가면 안 된다.
        std::span<const byte> innerPayload;

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            Core::ByteReader reader(payload);
            reader >> envelope;
            innerPayload = reader.ReadRemaining();
            return reader.IsValid();
        }
    };

    using G2WRelay = RelayPacket<PacketId::G2WRelay>;
    using W2GRelay = RelayPacket<PacketId::W2GRelay>;
    using W2ZRelay = RelayPacket<PacketId::W2ZRelay>;
    using Z2WRelay = RelayPacket<PacketId::Z2WRelay>;

    // 안쪽은 W2Z(입장·퇴장) 또는 클라이언트 원본 C2Z.
    using W2ZPlayerStream = PlayerStreamPacket<PacketId::W2ZPlayerStream>;
    // 안쪽은 Z2W(존 이동·퇴장 완료·UoW 스트림) 또는 존 이동 중이라 되돌린 클라이언트 원본 C2Z.
    using Z2WPlayerStream = PlayerStreamPacket<PacketId::Z2WPlayerStream>;
}
