#include "pch.h"
#include "Handler/W2GHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "App/GatewayPerf.h"

W2GHandler::W2GHandler(Core::SessionManager& sessionManager, Core::SessionHolder& worldLink)
    : _sessionManager(sessionManager)
    , _worldLink(worldLink)
{
    Register();
}

void W2GHandler::Register()
{
    _dispatcher.Register(this, &W2GHandler::HandleToClient);
    _dispatcher.Register(this, &W2GHandler::HandleDisconnectClient);
}

void W2GHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    _worldLink.Set(session);
    LOG.Info(ELogCategory::World, "World 연결 성공").KV("SessionId", session->Id());
}

void W2GHandler::OnPacket(const Core::Session::SPtr& session,
                                 const Core::PacketHeader& header,
                                 const std::span<const byte> payload)
{
    _dispatcher.Dispatch(static_cast<PacketId>(header.id), session, payload);
}

void W2GHandler::OnClosed(const Core::Session::SPtr& /*session*/, const std::error_code& reason)
{
    // 한계: 최초 연결 실패만 Connector 가 재시도한다. 연결된 뒤 끊기면 재연결하지 않는다.
    _worldLink.Clear();
    LOG.Warning(ELogCategory::World, "World 연결 끊김").KV("Message", reason.message());
}

void W2GHandler::HandleToClient(const Core::Session::SPtr& /*worldSession*/,
                                const Common::W2GRelay& packet)
{
    const auto clientSession = _sessionManager.Find(packet.envelope.clientSessionId);
    if (!clientSession)
    {
        return;
    }

    // 봉투는 서버 사이에서만 쓰므로 클라이언트에는 알맹이만 보낸다.
    clientSession->SendPacket(packet.envelope.innerPacketId, packet.innerPayload);
    GatewayPerf::Instance().AddRelay(packet.innerPayload.size());
}

void W2GHandler::HandleDisconnectClient(const Core::Session::SPtr& /*worldSession*/,
                                        const Common::W2GDisconnectClient& packet)
{
    // 지시와 끊김이 엇갈려 이미 닫혔으면 종료 통지는 벌써 World 로 갔다.
    const auto clientSession = _sessionManager.Find(packet.clientSessionId);
    if (!clientSession)
    {
        return;
    }

    // 이유는 싣지 않는다: 무패킷 시간 초과와 같은 계정 새 로그인이 같은 지시라 같은 ClientSessionId 의 World 로그로 가린다.
    LOG.Info(ELogCategory::Client, "World 의 끊기 지시(이유는 World 로그), 연결을 닫는다")
        .KV("ClientSessionId", packet.clientSessionId).KV("Remote", clientSession->RemoteAddress());
    clientSession->Close();
}
