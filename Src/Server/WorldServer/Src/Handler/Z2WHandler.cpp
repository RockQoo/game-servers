#include "pch.h"
#include "Handler/Z2WHandler.h"

#include "Processor/ProcessorIds.h"
#include "Processor/WorldMsg.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Network/Session.h"

void Z2WHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    LOG.Info(ELogCategory::Zone, "Zone 연결 수락")
        .KV("SessionId", session->Id()).KV("Remote", session->RemoteAddress());
}

void Z2WHandler::OnPacket(const Core::Session::SPtr& session,
                          const Core::PacketHeader& header,
                          const std::span<const byte> payload)
{
    // I/O 워커 스레드라 바이트만 넘긴다.
    RecvStreamBody body{};
    body.session = session;
    body.packetId = static_cast<PacketId>(header.id);
    body.payload.assign(payload.begin(), payload.end());

    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::OnRecvZoneStream, Ids().main, Core::OwnerId{static_cast<int64_t>(session->Id())},
        std::move(body));
}

void Z2WHandler::OnClosed(const Core::Session::SPtr& session, const std::error_code& /*reason*/)
{
    // 링크 수신과 같은 주인(끊긴 세션)으로 BASIC 에 넘겨 그 수신 뒤에 처리한다. 존 등록은 수신 단계에서
    // 바로 처리하므로 등록이 해제를 앞지르지 않는다.
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::OnZoneLinkClosed, Ids().main, Core::OwnerId{static_cast<int64_t>(session->Id())});
}
