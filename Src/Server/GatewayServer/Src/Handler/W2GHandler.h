#pragma once

#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Network/SessionHolder.h"

namespace Core
{
    class SessionManager;
}


// World 링크(Connector). OnSessionOpened 는 accept 가 아니라 connect 성공 때 불린다.
class W2GHandler final : public Core::IPacketHandler
{
public:
    W2GHandler(Core::SessionManager& sessionManager, Core::SessionHolder& worldLink);

    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;

private:
    void Register();
    void HandleToClient(const Core::Session::SPtr& worldSession, const Common::W2GRelay& packet);
    void HandleClientBundle(const Core::Session::SPtr& worldSession, const Common::W2GClientBundle& packet);

    // 소켓만 닫는다 -- 정리는 평소 끊김 길(C2GHandler::OnClosed → G2WClientDisconnected)이 한다.
    void HandleDisconnectClient(const Core::Session::SPtr& worldSession, const Common::W2GDisconnectClient& packet);

    Core::SessionManager& _sessionManager;
    Core::SessionHolder& _worldLink;
    Core::PacketDispatcher<PacketId, Core::Session::SPtr> _dispatcher;
};
