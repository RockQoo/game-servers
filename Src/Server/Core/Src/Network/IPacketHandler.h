#pragma once

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

namespace Core
{
    // 모든 콜백이 I/O 스레드에서 불린다: 공유 게임 상태를 직접 건드리지 말고 로직 레인으로 넘긴다.
    class IPacketHandler
    {
    public:
        virtual ~IPacketHandler() = default;

        // accept·connect 성공 둘 다 여기로 온다(별도 OnConnected 없음).
        virtual void OnSessionOpened(const Session::SPtr& session) = 0;

        virtual void OnPacket(const Session::SPtr& session,
                              const PacketHeader& header,
                              const std::span<const byte> payloadBytes) = 0;

        virtual void OnClosed(const Session::SPtr& session, const std::error_code& reason) = 0;
    };
}
