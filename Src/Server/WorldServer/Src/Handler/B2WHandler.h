#pragma once

#include "Server/Core/Src/Network/IPacketHandler.h"

// BotServer 링크(world.cfg ports.bot). G2WHandler 처럼 소켓 스레드에서는 BASIC 레인으로 넘기기만 한다.
// 열림·수신·닫힘이 모두 같은 주인(링크 세션 id)이라 그 순서대로 처리된다.
class B2WHandler final : public Core::IPacketHandler
{
public:
    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;
};
