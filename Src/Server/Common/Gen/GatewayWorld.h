// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/gateway-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>

#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 클라이언트가 붙었다. **보내는 건 GatewayServer 프로세스**라 C2W 가 아니라 G2W 다
    // (접두사는 "실제로 소켓에 쓰는 프로세스" 기준이다). 누구인지는 G2WRelay 봉투의 clientSessionId 가 말하므로
    // 본문이 없다.
    struct G2WClientConnected
    {
        static constexpr PacketId kPacketId = PacketId::G2WClientConnected;
        static constexpr size_t kWireBytes = 0;   // 와이어 고정 크기(생성기 계산)

        SERIALIZE_FIELDS()
    };

    // 클라이언트가 끊겼다. G2WClientConnected 와 같은 이유로 본문이 없다.
    struct G2WClientDisconnected
    {
        static constexpr PacketId kPacketId = PacketId::G2WClientDisconnected;
        static constexpr size_t kWireBytes = 0;   // 와이어 고정 크기(생성기 계산)

        SERIALIZE_FIELDS()
    };
}
