#include "pch.h"
#include "Handler/G2WHandler.h"

#include "Processor/ProcessorIds.h"
#include "Processor/WorldMsg.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Network/Session.h"

void G2WHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    LOG.Info(ELogCategory::Gateway, "Gateway 연결 수락")
        .KV("SessionId", session->Id()).KV("Remote", session->RemoteAddress());
}

void G2WHandler::OnPacket(const Core::Session::SPtr& session,
                          const Core::PacketHeader& header,
                          const std::span<const byte> payload)
{
    Common::PushRecvStream<Core::EProducerType::Basic>(EWorldMsg::OnRecvStream, Ids().main,
                                                       Core::OwnerId{static_cast<int64_t>(session->Id())}, session,
                                                       header, payload);
}

void G2WHandler::OnClosed(const Core::Session::SPtr& session, const std::error_code& /*reason*/)
{
    LOG.Info(ELogCategory::Gateway, "Gateway 연결 종료").KV("SessionId", session->Id());

    // 정리는 BASIC 에서 한다. 이 링크의 수신과 같은 주인이라, 끊기기 전에 받은 패킷이 먼저 처리된다.
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::OnGatewayLinkClosed, Ids().main, Core::OwnerId{static_cast<int64_t>(session->Id())});
}
