// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/gateway-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketVisit.h"

namespace Common
{
    // 클라이언트가 붙었다. **보내는 건 GatewayServer 프로세스**라 C2W 가 아니라 G2W 다
    // (접두사는 "실제로 소켓에 쓰는 프로세스" 기준이다). 누구인지는 앞 8바이트 세션ID 가 말하므로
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

    // World -> Gateway. 그 클라이언트 연결을 끊어라. World 가 접속 뒤(로그인 전 포함 -- 접속 시각부터 센다, 로그인 DB 왕복 중 제외)
    // world.cfg keepalive.timeout_ms 동안 그 클라이언트의 패킷을 하나도 못 받았을 때 보낸다(조용히 죽은 연결 정리). Gateway 는 소켓만 닫고(Session::Close), 정리는 평소 끊김 길
    // (OnClosed -> G2WClientDisconnected -> World 두 단계 퇴장)을 탄다. 봉투가 아니라 본문에 세션을 싣는다 -- 안쪽 패킷이 없는
    // Gateway 앞 지시라 W2GRelay 에 실을 것이 없다.
    struct W2GDisconnectClient
    {
        static constexpr PacketId kPacketId = PacketId::W2GDisconnectClient;
        static constexpr size_t kWireBytes = 8;   // 와이어 고정 크기(생성기 계산)

        // 끊을 클라이언트 세션(Gateway 가 매긴 번호, Gateway -> World 패킷 앞 8바이트 세션ID 와 같은 값)
        uint64_t clientSessionId{};

        SERIALIZE_FIELDS(clientSessionId)
    };

    // Shared/Schema/gateway-world.yml 패킷 하나를 풀어 visitor(패킷&)로 부른다. visitor 가 받지 않는 패킷·이 파일에 없는 id 는 NotHandled, 풀기 실패는 Malformed.
    template <typename TVisitor>
    [[nodiscard]] Core::EPacketVisit VisitGatewayWorldPacket(const PacketId id, const std::span<const std::byte> payload, TVisitor&& visitor)
    {
        switch (id)
        {
        case PacketId::G2WClientConnected: return Core::VisitPacketAs<G2WClientConnected>(payload, visitor);
        case PacketId::G2WClientDisconnected: return Core::VisitPacketAs<G2WClientDisconnected>(payload, visitor);
        case PacketId::W2GDisconnectClient: return Core::VisitPacketAs<W2GDisconnectClient>(payload, visitor);
        default: return Core::EPacketVisit::NotHandled;
        }
    }
}
