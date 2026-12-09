#include "pch.h"
#include "Handler/B2WHandler.h"

#include "Processor/ProcessorIds.h"
#include "Processor/WorldMsg.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Network/Session.h"

void B2WHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    LOG.Info(ELogCategory::General, "BotServer 연결 수락")
        .KV("SessionId", session->Id()).KV("Remote", session->RemoteAddress());

    RecvStreamBody body{};
    body.session = session;
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::OnBotLinkOpened, Ids().main, Core::OwnerId{static_cast<int64_t>(session->Id())}, std::move(body));
}

void B2WHandler::OnPacket(const Core::Session::SPtr& session,
                          const Core::PacketHeader& header,
                          const std::span<const byte> payload)
{
    RecvStreamBody body{};
    body.session = session;
    body.packetId = static_cast<PacketId>(header.id);
    body.payload.assign(payload.begin(), payload.end());

    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::OnRecvBotStream, Ids().main, Core::OwnerId{static_cast<int64_t>(session->Id())}, std::move(body));
}

void B2WHandler::OnClosed(const Core::Session::SPtr& session, const std::error_code& /*reason*/)
{
    LOG.Warning(ELogCategory::General, "BotServer 연결 종료").KV("SessionId", session->Id());

    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::OnBotLinkClosed, Ids().main, Core::OwnerId{static_cast<int64_t>(session->Id())});
}
