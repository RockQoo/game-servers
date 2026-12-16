#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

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

    // innerPayloadBytes 는 인자로 받은 버퍼의 subspan 이다 -- 그 버퍼보다 오래 들고 있으면 안 된다.
    struct RelayView
    {
        RelayEnvelope envelope{};
        std::span<const byte> innerPayloadBytes;
    };

    // 봉투 필드 + "남은 전부" 안쪽. envelopeBytes 는 그 봉투의 k...EnvelopeBytes(미리 한 번에 잡는다).
    template <typename TEnvelope>
    [[nodiscard]] std::vector<byte> WrapEnvelope(const TEnvelope& envelope, const size_t envelopeBytes,
                                                 const std::span<const byte> innerPayloadBytes)
    {
        Core::ByteWriter writer;
        writer.Reserve(envelopeBytes + innerPayloadBytes.size());
        writer << envelope;
        writer.WriteRaw(innerPayloadBytes);
        return writer.TakeBuffer();
    }

    [[nodiscard]] inline std::vector<byte> WrapRelay(const uint64_t clientSessionId,
                                                     const uint16_t innerPacketId,
                                                     const std::span<const byte> innerPayloadBytes)
    {
        return WrapEnvelope(RelayEnvelope{.clientSessionId = clientSessionId, .innerPacketId = innerPacketId},
                            kRelayEnvelopeBytes, innerPayloadBytes);
    }

    [[nodiscard]] inline std::optional<RelayView> UnwrapRelay(const std::span<const byte> payloadBytes)
    {
        RelayView view;
        Core::ByteReader reader(payloadBytes);
        reader >> view.envelope;
        view.innerPayloadBytes = reader.ReadRemaining();
        if (!reader.IsValid())
        {
            return std::nullopt;
        }
        return view;
    }

    // id 마다 구조체 하나: kPacketId 가 하나여야 Register(this, &X::Handle) 한 형태로 등록된다.
    // innerPayloadBytes·rawBytes 는 수신 버퍼의 subspan 이다 -- 핸들러 밖으로 들고 나가면 안 된다.
    template <PacketId TPacketId>
    struct RelayPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        RelayEnvelope envelope{};
        std::span<const byte> innerPayloadBytes;
        // 봉투째 다음 홉으로 넘길 때 다시 WrapRelay 하는 할당을 피한다
        std::span<const byte> rawBytes;

        [[nodiscard]] bool TryParse(const std::span<const byte> payloadBytes)
        {
            const auto view = UnwrapRelay(payloadBytes);
            if (!view)
            {
                return false;
            }

            envelope = view->envelope;
            innerPayloadBytes = view->innerPayloadBytes;
            rawBytes = payloadBytes;
            return true;
        }
    };

    // Gateway -> World: 헤더의 패킷ID 는 클라이언트가 보낸 그대로, 패킷 데이터 앞 8바이트만 세션ID 다.
    // 이 링크로는 한 클라이언트의 일(클라이언트 패킷·접속·끊김)만 가므로 바깥 패킷ID 로 모양을 가를 필요가 없다.
    inline constexpr size_t kClientSessionPrefixBytes = sizeof(uint64_t);

    [[nodiscard]] inline std::vector<byte> PrependClientSession(const uint64_t clientSessionId,
                                                                const std::span<const byte> data)
    {
        std::vector<byte> bytes(kClientSessionPrefixBytes + data.size());
        std::memcpy(bytes.data(), &clientSessionId, sizeof(clientSessionId));
        if (!data.empty())
        {
            std::memcpy(bytes.data() + kClientSessionPrefixBytes, data.data(), data.size());
        }
        return bytes;
    }

    // data 는 인자로 받은 버퍼의 subspan 이다 -- 그 버퍼보다 오래 들고 있으면 안 된다.
    struct ClientSessionView
    {
        uint64_t clientSessionId{};
        std::span<const byte> data;
    };

    [[nodiscard]] inline std::optional<ClientSessionView> SplitClientSession(
        const std::span<const byte> payloadBytes) noexcept
    {
        if (payloadBytes.size() < kClientSessionPrefixBytes)
        {
            return std::nullopt;
        }
        ClientSessionView view;
        std::memcpy(&view.clientSessionId, payloadBytes.data(), sizeof(view.clientSessionId));
        view.data = payloadBytes.subspan(kClientSessionPrefixBytes);
        return view;
    }

    // World <-> Zone 사람 단위 봉투. playerId 로 받는 쪽이 BASIC 레인을 고른다(받는 쪽에 세션 -> playerId 표가 필요 없다).
    // clientSessionId 는 재접속하면 바뀌므로 끊긴 접속의 늦은 메시지를 새 접속 것으로 받지 않게 비교한다.
    // Gateway 홉은 로그인 전에도 오가 playerId 를 모르므로 세션ID 만 붙인다.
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
                                                            const std::span<const byte> innerPayloadBytes)
    {
        return WrapEnvelope(PlayerStreamEnvelope{.playerId = playerId, .clientSessionId = clientSessionId,
                                                 .innerPacketId = innerPacketId},
                            kPlayerStreamEnvelopeBytes, innerPayloadBytes);
    }

    template <PacketId TPacketId>
    struct PlayerStreamPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        PlayerStreamEnvelope envelope{};

        // 수신 버퍼의 subspan 이다 -- 핸들러 밖으로 들고 나가면 안 된다.
        std::span<const byte> innerPayloadBytes;

        [[nodiscard]] bool TryParse(const std::span<const byte> payloadBytes)
        {
            Core::ByteReader reader(payloadBytes);
            reader >> envelope;
            innerPayloadBytes = reader.ReadRemaining();
            return reader.IsValid();
        }
    };

    // 클라이언트행 묶음(Z2WClientBundle -> W2GClientBundle). Gateway 하나에 갈 원본 패킷을 프레임 하나에 싣는다.
    // Z2W 본문 = [gatewayLinkId:u64] + W2G 본문, W2G 본문 = [count:u32] + 기록 count 개, 기록 =
    // [clientSessionId:u64][innerPacketId:u16][innerSize:u32][안쪽]. World 는 앞 8바이트만 읽고 나머지를 복사 없이
    // 넘긴다. 같은 클라이언트의 기록은 넣은 순서대로 Gateway 가 앞에서부터 보낸다. 자세히: Docs/client-bundle.html
    inline constexpr size_t kClientBundleLinkBytes = sizeof(uint64_t);
    inline constexpr size_t kClientBundleCountBytes = sizeof(uint32_t);
    inline constexpr size_t kClientBundleRecordHeadBytes = sizeof(uint64_t) + sizeof(uint16_t) + sizeof(uint32_t);
    // 기록 머리 [clientSessionId u64][innerPacketId u16][innerSize u32] 안 위치
    inline constexpr size_t kClientBundleRecordPacketIdOffset = sizeof(uint64_t);
    inline constexpr size_t kClientBundleRecordSizeOffset = sizeof(uint64_t) + sizeof(uint16_t);

    // 한 Gateway 몫의 Z2W 프레임(헤더 포함)을 바로 쌓는다: 비울 때 헤더만 채워 소켓 함에 넘긴다(다시 복사하지 않게).
    class ClientBundleFrame
    {
    public:
        explicit ClientBundleFrame(const uint64_t gatewayLinkId) noexcept : _gatewayLinkId(gatewayLinkId) {}

        [[nodiscard]] uint64_t GatewayLinkId() const noexcept { return _gatewayLinkId; }
        [[nodiscard]] bool IsEmpty() const noexcept { return _count == 0; }

        // 기록 하나만 든 묶음도 maxBody 를 넘으면 보낼 수 없다.
        [[nodiscard]] static constexpr bool CanFitAlone(const size_t innerSize, const uint32_t maxBody) noexcept
        {
            return kClientBundleLinkBytes + kClientBundleCountBytes + kClientBundleRecordHeadBytes + innerSize
                <= maxBody;
        }

        [[nodiscard]] bool CanFit(const size_t innerSize, const uint32_t maxBody) const noexcept
        {
            const size_t body = _count == 0 ? kClientBundleLinkBytes + kClientBundleCountBytes
                                            : _frameBytes.size() - Core::PacketHeader::HeaderSize();
            return body + kClientBundleRecordHeadBytes + innerSize <= maxBody;
        }

        // 전제: CanFit 가 참.
        void Add(const uint64_t clientSessionId, const uint16_t innerPacketId, const std::span<const byte> innerBytes)
        {
            if (_count == 0)
            {
                _frameBytes.resize(kFirstRecordOffset);
                std::memcpy(_frameBytes.data() + Core::PacketHeader::HeaderSize(), &_gatewayLinkId,
                            sizeof(_gatewayLinkId));
            }
            const auto innerSize = static_cast<uint32_t>(innerBytes.size());
            // resize 로 늘리면 받는 사람마다 기록 크기만큼 0 을 채운 뒤 다시 쓴다: 머리와 안쪽을 차례로 붙인다.
            std::array<byte, kClientBundleRecordHeadBytes> headBytes{};
            std::memcpy(headBytes.data(), &clientSessionId, sizeof(clientSessionId));
            std::memcpy(headBytes.data() + kClientBundleRecordPacketIdOffset, &innerPacketId, sizeof(innerPacketId));
            std::memcpy(headBytes.data() + kClientBundleRecordSizeOffset, &innerSize, sizeof(innerSize));
            _frameBytes.insert(_frameBytes.end(), headBytes.begin(), headBytes.end());
            _frameBytes.insert(_frameBytes.end(), innerBytes.begin(), innerBytes.end());
            ++_count;
        }

        // 헤더·개수를 채워 outBytes 뒤에 붙이고 빈 묶음으로 돌아간다. outBytes 이 비었으면 버퍼를 맞바꿔 복사하지 않는다.
        void MoveTo(std::vector<byte>& outBytes)
        {
            if (_count == 0)
            {
                return;
            }
            const Core::PacketHeader header{
                .bodySize = static_cast<uint32_t>(_frameBytes.size() - Core::PacketHeader::HeaderSize()),
                .id = static_cast<uint16_t>(PacketId::Z2WClientBundle),
            };
            std::memcpy(_frameBytes.data(), &header, sizeof(header));
            std::memcpy(_frameBytes.data() + Core::PacketHeader::HeaderSize() + kClientBundleLinkBytes, &_count,
                        sizeof(_count));
            if (outBytes.empty())
            {
                outBytes.swap(_frameBytes);
            }
            else
            {
                outBytes.insert(outBytes.end(), _frameBytes.begin(), _frameBytes.end());
            }
            _frameBytes.clear();
            _count = 0;
        }

    private:
        static constexpr size_t kFirstRecordOffset =
            Core::PacketHeader::HeaderSize() + kClientBundleLinkBytes + kClientBundleCountBytes;

        uint64_t _gatewayLinkId{};
        uint32_t _count{};
        std::vector<byte> _frameBytes;
    };

    [[nodiscard]] inline std::optional<uint64_t> PeekClientBundleLink(
        const std::span<const byte> z2wPayloadBytes) noexcept
    {
        if (z2wPayloadBytes.size() < kClientBundleLinkBytes + kClientBundleCountBytes)
        {
            return std::nullopt;
        }
        uint64_t gatewayLinkId{};
        std::memcpy(&gatewayLinkId, z2wPayloadBytes.data(), sizeof(gatewayLinkId));
        return gatewayLinkId;
    }

    struct ClientBundleRecord
    {
        uint64_t clientSessionId{};
        uint16_t innerPacketId{};
        // 받은 버퍼의 subspan
        std::span<const byte> innerPayloadBytes;
    };

    // W2G 본문의 기록을 앞에서부터 넘긴다. 형식이 틀리면(개수·길이가 남은 바이트와 안 맞음) 거기서 멈추고 false -- 앞 기록은 이미 넘겼다.
    template <typename TFunc>
    [[nodiscard]] bool TryForEachClientBundleRecord(const std::span<const byte> w2gPayloadBytes, TFunc&& func)
    {
        if (w2gPayloadBytes.size() < kClientBundleCountBytes)
        {
            return false;
        }
        uint32_t count{};
        std::memcpy(&count, w2gPayloadBytes.data(), sizeof(count));
        size_t at = kClientBundleCountBytes;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (w2gPayloadBytes.size() - at < kClientBundleRecordHeadBytes)
            {
                return false;
            }
            ClientBundleRecord record;
            uint32_t innerSize{};
            std::memcpy(&record.clientSessionId, w2gPayloadBytes.data() + at, sizeof(record.clientSessionId));
            std::memcpy(&record.innerPacketId, w2gPayloadBytes.data() + at + kClientBundleRecordPacketIdOffset,
                        sizeof(record.innerPacketId));
            std::memcpy(&innerSize, w2gPayloadBytes.data() + at + kClientBundleRecordSizeOffset, sizeof(innerSize));
            at += kClientBundleRecordHeadBytes;
            if (w2gPayloadBytes.size() - at < innerSize)
            {
                return false;
            }
            record.innerPayloadBytes = w2gPayloadBytes.subspan(at, innerSize);
            at += innerSize;
            func(record);
        }
        return at == w2gPayloadBytes.size();
    }

    struct W2GClientBundle
    {
        static constexpr PacketId kPacketId = PacketId::W2GClientBundle;

        // 수신 버퍼의 subspan 이다 -- 핸들러 밖으로 들고 나가면 안 된다. 기록은 TryForEachClientBundleRecord 로 읽는다.
        std::span<const byte> payloadBytes;

        [[nodiscard]] bool TryParse(const std::span<const byte> bytes)
        {
            payloadBytes = bytes;
            return bytes.size() >= kClientBundleCountBytes;
        }
    };

    using W2GRelay = RelayPacket<PacketId::W2GRelay>;
    using W2ZRelay = RelayPacket<PacketId::W2ZRelay>;
    using Z2WRelay = RelayPacket<PacketId::Z2WRelay>;

    // 안쪽은 W2Z(입장·퇴장) 또는 클라이언트 원본 C2Z.
    using W2ZPlayerStream = PlayerStreamPacket<PacketId::W2ZPlayerStream>;
    // 안쪽은 Z2W(존 이동·퇴장 완료·UoW 스트림) 또는 존 이동 중이라 되돌린 클라이언트 원본 C2Z.
    using Z2WPlayerStream = PlayerStreamPacket<PacketId::Z2WPlayerStream>;
}
