#pragma once

namespace Core
{
    // [bodySize:4][id:2][본문] 리틀 엔디안, 빈틈 없음. 본문 상한은 헤더가 아니라 연결마다(PacketLimits) 정한다.
#pragma pack(push, 1)
    struct PacketHeader
    {
        // 헤더를 제외한 본문(payload) 크기(바이트)
        uint32_t bodySize{};
        // 애플리케이션이 정의하는 패킷 타입 id
        uint16_t id{};

        [[nodiscard]] static constexpr size_t HeaderSize() noexcept
        {
            return sizeof(uint32_t) + sizeof(uint16_t);
        }
    };
#pragma pack(pop)

    static_assert(sizeof(PacketHeader) == PacketHeader::HeaderSize(), "PacketHeader는 6바이트로 빈틈없이 패킹되어야 한다");

    // Core 는 상대가 누구인지 모르고 숫자만 받는다(AddListener/AddConnector 에서 그 포트·링크 전체에). 받기 초과는 바로 끊고,
    // 보내기 초과는 쓰기 전에 버린다. 함정: 짝이 되는 두 값은 같게 둔다(maxSendBody 가 상대 maxReceiveBody 보다 크면 상대가 끊는다).
    struct PacketLimits
    {
        uint32_t maxReceiveBody{};
        uint32_t maxSendBody{};
    };
}
