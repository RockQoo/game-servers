#pragma once

#include <array>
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

    inline constexpr int32_t kPacketIdBandSize = 1000;
    // 대역 번호(id / kPacketIdBandSize) 차례의 방향. 표 밖 대역은 Unknown.
    inline constexpr auto kPacketBandDirections = std::to_array<EPacketDirection>({
        EPacketDirection::C2Z, EPacketDirection::Z2C, EPacketDirection::C2W, EPacketDirection::W2C,
        EPacketDirection::G2W, EPacketDirection::W2G, EPacketDirection::W2Z, EPacketDirection::Z2W,
        EPacketDirection::W2B, EPacketDirection::B2W,
    });

    [[nodiscard]] constexpr EPacketDirection DirectionOf(const PacketId id) noexcept
    {
        const auto band = static_cast<size_t>(static_cast<uint16_t>(id) / kPacketIdBandSize);
        return band < kPacketBandDirections.size() ? kPacketBandDirections[band] : EPacketDirection::Unknown;
    }

    // C2Z [1, 999]·C2W [2000, 2999] 만. 그 밖은 조작이거나 버그다(Gateway 는 끊고, World 는 버린다).
    // 0 은 DirectionOf 로는 C2Z 지만 대역이 1 부터라 뺀다.
    [[nodiscard]] constexpr bool IsClientPacket(const uint16_t rawId) noexcept
    {
        const auto direction = DirectionOf(static_cast<PacketId>(rawId));
        return rawId != 0 && (direction == EPacketDirection::C2Z || direction == EPacketDirection::C2W);
    }
}
