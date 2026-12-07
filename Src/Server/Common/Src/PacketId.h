#pragma once

#include <cstdint>

// Common::PacketId 열거형(번호·대역·폐기 번호)은 Shared/Schema/packet.yml 이 원본이고 Gen/Packet.h 로 생성된다(클라이언트 C# 도 같은 원본).
// 패킷을 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. 전역 노출(`using Common::PacketId;`)도 생성물에 있다.
// 이 파일은 그 값으로 하는 판정(방향·클라이언트 패킷인가)만 둔다.
#include "Server/Common/Gen/Packet.h"

namespace Common
{
    // 대역에서 되뽑은 방향. 타입을 방향별로 쪼개지 않는 대신 이 값으로 검증한다.
    enum class EPacketDirection : uint8_t
    {
        Unknown = 0,
        C2Z, Z2C, C2W, W2C, G2W, W2G, W2Z, Z2W,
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
        default: return EPacketDirection::Unknown;
        }
    }

    // **클라이언트가 보낼 수 있는 id 인가** = 클라이언트 → 서버 대역(C2Z [1, 999]·C2W [2000, 2999]).
    // Gateway 가 클라이언트에게서 받은 패킷(C2GHandler, 아니면 끊는다)과 World 가 G2WRelay 봉투 안쪽(innerPacketId)을 볼 때 쓴다.
    // 중계 서버는 봉투 안을 해석하지 않지만 "클라이언트가 보낸 패킷이 들어 있다"는 것만은 값 하나로 확인할 수 있다.
    // 서버 → 클라이언트 대역(Z2C·W2C)과 서버 내부 링크 대역은 클라이언트가 보낼 일이 없으므로 조작이거나 버그다(리뷰 C1-02).
    // 0 은 C2Z 몫(DirectionOf)이지만 대역은 1 부터라 뺀다.
    [[nodiscard]] constexpr bool IsClientPacket(const uint16_t rawId) noexcept
    {
        const auto direction = DirectionOf(static_cast<PacketId>(rawId));
        return rawId != 0 && (direction == EPacketDirection::C2Z || direction == EPacketDirection::C2W);
    }
}
