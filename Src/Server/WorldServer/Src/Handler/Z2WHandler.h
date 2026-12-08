#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"
#include "Server/Core/Src/Network/IPacketHandler.h"

// G2WHandler 처럼 프레임을 BASIC 레인으로 넘기기만 한다. 존 링크는 패킷마다 주인이 달라 껍질 까기가 더 무거워
// 더더욱 소켓 스레드에서 하지 않는다.
class Z2WHandler final : public Core::IPacketHandler
{
public:
    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;
};
