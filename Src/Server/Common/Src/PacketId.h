#pragma once

#include <cstdint>

// PacketId 원본은 Shared/Schema/packet.yml(Gen/Packet.h). 이 파일은 그 값으로 하는 판정만 둔다.
#include "Server/Common/Gen/Packet.h"

namespace Common
{
    // 1000 단위 대역에서 되뽑은 방향. 타입을 방향별로 쪼개지 않는 대신 이 값으로 검증한다.
    enum class EPacketDirection : uint8_t
    {
        Unknown = 0,
        C2Z, Z2C, C2W, W2C, G2W, W2G, W2Z, Z2W, W2B, B2W,
    };

    [[nodiscard]] constexpr EPacketDirection DirectionOf(const PacketId id) noexcept
    {
        switch (static_cast<uint16_t>(id) / 1000)
        {
        case 0: return EPacketDirection::C2Z;
        case 1: return EPacketDirection::Z2C;
        case 2: return EPacketDirection::C2W;
        case 3: return EPacketDirection::W2C;
        case 4: return EPacketDirection::G2W;
        case 5: return EPacketDirection::W2G;
        case 6: return EPacketDirection::W2Z;
        case 7: return EPacketDirection::Z2W;
        case 8: return EPacketDirection::W2B;
        case 9: return EPacketDirection::B2W;
        default: return EPacketDirection::Unknown;
        }
    }

    // C2Z [1, 999]·C2W [2000, 2999] 만. 그 밖은 조작이거나 버그다(Gateway 는 끊고, World 는 버린다).
    // 0 은 DirectionOf 로는 C2Z 지만 대역이 1 부터라 뺀다.
    [[nodiscard]] constexpr bool IsClientPacket(const uint16_t rawId) noexcept
    {
        const auto direction = DirectionOf(static_cast<PacketId>(rawId));
        return rawId != 0 && (direction == EPacketDirection::C2Z || direction == EPacketDirection::C2W);
    }
}
