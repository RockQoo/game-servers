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


// Gateway -> World 아웃바운드 연결(Core::Connector로 생성)의 IPacketHandler.
// World가 보낸 ToClient envelope을 벗겨서 clientSessionId에 해당하는 로컬 클라이언트
// 세션으로 그대로 전달한다. OnSessionOpened는 accept가 아니라 connect 성공 시 호출된다
// (Core::Connector 주석 참고 -- 인터페이스를 그대로 재사용).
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

    // World 의 끊기 지시(무패킷 시간 초과, 같은 계정 새 로그인이 옛 접속을 밀어낼 때). **소켓만 닫는다** -- 정리는 평소 끊김 길(C2GHandler::OnClosed → G2WClientDisconnected)이 한다.
    void HandleDisconnectClient(const Core::Session::SPtr& worldSession, const Common::W2GDisconnectClient& packet);

    Core::SessionManager& _sessionManager;
    Core::SessionHolder& _worldLink;
    Core::PacketDispatcher<PacketId, Core::Session::SPtr> _dispatcher;
};
