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
    // 최초 연결 실패는 Connector가 알아서 재시도하지만, 한 번 연결된 뒤 끊기는 경우의
    // 재연결은 학습 범위 밖으로 남겨둔다(재연결하려면 Connector를 다시 Start()해야 함).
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

    // 알맹이만 보낸다 -- 봉투는 서버 사이에서만 쓰는 것이라 클라이언트가 모른다.
    clientSession->SendPacket(packet.envelope.innerPacketId, packet.innerPayload);
    GatewayPerf::Instance().AddRelay(packet.innerPayload.size());
}

void W2GHandler::HandleDisconnectClient(const Core::Session::SPtr& /*worldSession*/,
                                        const Common::W2GDisconnectClient& packet)
{
    // 이미 닫혔으면(지시와 끊김이 엇갈림) 할 일이 없다 -- 그 접속 종료는 벌써 World 로 갔다.
    const auto clientSession = _sessionManager.Find(packet.clientSessionId);
    if (!clientSession)
    {
        return;
    }

    // 이유는 싣지 않는다(5차 리뷰 C1-03): 무패킷 시간 초과(World Warning "클라이언트 무패킷 시간 초과")와 같은 계정 새 로그인
    // (World Info "같은 계정의 앞선 접속이 남아 있어 로그인을 잠시 거절", CutPrevious true) 둘 다 이 지시다 -- 같은 ClientSessionId 로 World 로그와 맞춰 본다.
    LOG.Info(ELogCategory::Client, "World 의 끊기 지시(이유는 World 로그), 연결을 닫는다")
        .KV("ClientSessionId", packet.clientSessionId).KV("Remote", clientSession->RemoteAddress());
    clientSession->Close();
}
