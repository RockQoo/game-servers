#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// **전송 계층.** 콘텐츠 패킷(SERIALIZE_FIELDS)과 달리 봉투 뒤의 안쪽 패킷은 길이 없이 "남은 전부"다 --
// 프레임 헤더(PacketHeader)에 이미 길이가 있어서 다시 싣지 않는다. 중계 서버는 안쪽을 해석하지도
// 복사하지도 않고 넘긴다. 봉투 자체의 필드는 다른 패킷처럼 SERIALIZE_FIELDS 로 읽고 쓴다.
namespace Common
{
    // Gateway<->World, World<->Zone 두 홉 모두에서 재사용하는 "이 패킷이 어느 클라이언트
    // 것인지" 태그. 실제 게임 패킷(Move/Chat/MailAdd 등 ClientPackets.h 의 원본 패킷)을
    // 그대로 뒤에 이어붙이고, 이 헤더만 보고 라우팅한다 -- 소켓 하나(Gateway<->World,
    // Zone<->World 연결)로 여러 플레이어의 패킷을 다중화하기 위함이다. 중계 서버(Gateway/
    // World)는 innerPacketId/바디의 내용을 해석할 필요가 없다 -- clientSessionId만 보고
    // 어디로 그대로 전달할지만 결정하면 된다(그래서 대부분의 중계 코드는 페이로드를 그대로
    // 재전송한다).
    struct RelayEnvelope
    {
        uint64_t clientSessionId{};
        uint16_t innerPacketId{};

        SERIALIZE_FIELDS(clientSessionId, innerPacketId)
    };

    // 클라이언트 패킷은 홉을 지날 때마다 이 봉투에 한 번 더 감싸이므로, 콘텐츠가 쓸 수 있는
    // 실질 예산은 프레임 본문 상한(Common::kMaxFrameBodyBytes)보다 이만큼 작다(ContentLimit.h 의 상한들이 이를 전제한다).
    // 와이어 크기(8 + 2)다. 필드가 바뀌면 와이어 포맷과 콘텐츠 예산이 함께 바뀐다.
    inline constexpr size_t kRelayEnvelopeBytes = sizeof(uint64_t) + sizeof(uint16_t);

    // 봉투를 벗긴 결과. 봉투 자체와 그 뒤에 이어 붙은 원본 패킷을 같이 돌려준다.
    // **innerPayload 는 인자로 받은 버퍼를 가리킨다** -- 복사가 아니라 subspan 이므로
    // 그 버퍼보다 오래 들고 있으면 안 된다.
    struct RelayView
    {
        RelayEnvelope envelope{};
        std::span<const byte> innerPayload;
    };

    // 봉투를 씌운다. 중계 홉 네 개(G2WRelay/W2GRelay/W2ZRelay/Z2WRelay)가 전부 이 모양이라
    // 여기 한 곳에 둔다 -- 예전에는 같은 네 줄이 Handler 와 Processor 열 곳에 흩어져 있었다.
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

    // 봉투를 벗긴다. 봉투가 다 안 왔으면 nullopt -- 호출부가 그대로 버리면 된다.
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

    // 중계 패킷 넷의 받는 쪽 구조체. **봉투는 공유하되 패킷 구조체는 id 마다 하나씩** 둔다 --
    // `kPacketId` 는 값이 하나여야 해서 넷이 공유할 수 없고, 그것이 있어야 등록이
    // `Register(this, &X::Handle)` 한 형태로 통일된다.
    //
    // **수명 주의**: `innerPayload`/`raw` 는 복사가 아니라 수신 버퍼를 가리키는 subspan 이다.
    // 핸들러 스코프를 넘겨 들고 있으면 안 된다(패킷 구조체 공통 규약).
    //
    // `raw` 가 따로 있는 이유: 중계는 **봉투째 그대로** 다음 홉으로 넘기는 경우가 있어서
    // (World 가 Gateway<->Zone 사이에서 그렇다) 원본 바이트가 필요하다. 없으면 다시
    // `WrapRelay` 로 조립해야 해서 중계 경로에 할당이 생긴다.
    template <PacketId TPacketId>
    struct RelayPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        RelayEnvelope envelope{};
        std::span<const byte> innerPayload;  // 봉투 뒤 -- 안쪽으로 넘길 때
        std::span<const byte> raw;           // 본문 전체 -- 봉투째 재전송할 때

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

    // ── World <-> Zone 사람 단위 봉투 ─────────────────────────────────────────
    //
    // 공용 RelayEnvelope 와 달리 **playerId 가 앞에 하나 더 붙는다.** 로그인 뒤 World 와 Zone 사이를
    // 오가는 사람 단위 패킷은 전부 이 봉투에 실린다(W2ZPlayerStream, Z2WPlayerStream).
    //
    // - playerId: 누구 것인가. 양쪽 BASIC 레인의 주인이라, 봉투를 까는 단계가 이 값으로 레인을 고른다.
    //   보내는 쪽이 이미 아는 값을 실어 보내는 편이 받는 쪽에 세션 -> playerId 표를 두는 것보다 싸고,
    //   표를 입·퇴장마다 맞출 일도 없다.
    // - clientSessionId: 어느 접속인가. 재접속하면 playerId 는 같고 이 값만 바뀐다 -- 끊긴 접속의 늦은
    //   메시지(퇴장 완료, 존 이동 요청)를 새 접속의 것으로 받지 않게 이 값을 비교한다. 클라이언트로
    //   돌려보낼 때(Z2WRelay)의 주소이기도 하다.
    //
    // Gateway 홉(G2W/W2G)은 playerId 를 모르므로(로그인 전에도 오간다) RelayEnvelope 을 쓴다.
    struct PlayerStreamEnvelope
    {
        int64_t playerId{};
        uint64_t clientSessionId{};
        uint16_t innerPacketId{};

        SERIALIZE_FIELDS(playerId, clientSessionId, innerPacketId)
    };

    // 사람 단위 봉투의 와이어 크기(8 + 8 + 2). 서버끼리 오가는 사람 단위 패킷이 쓸 수 있는 본문 예산은
    // 프레임 본문 상한(Common::kMaxFrameBodyBytes) 보다 이만큼 작다. Gateway 는 클라이언트 받기 상한 + 이 값 ≤ 서버 링크 상한을 기동 때 본다
    // (GatewayConfig.cpp kLargestEnvelope) -- 클라이언트 원본을 이보다 큰 봉투로 싸는 길을 만들면 그 검사도 고친다.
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

    // 사람 단위 봉투의 받는 쪽. 봉투를 까고 안쪽을 그대로 가리킨다. 방향마다 id 가 달라 RelayPacket 처럼
    // id 를 템플릿 인자로 받는다.
    template <PacketId TPacketId>
    struct PlayerStreamPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        PlayerStreamEnvelope envelope{};

        // **복사가 아니라 수신 버퍼를 가리키는 subspan 이다.** 핸들러 스코프를 넘겨
        // 들고 있으면 안 된다.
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
