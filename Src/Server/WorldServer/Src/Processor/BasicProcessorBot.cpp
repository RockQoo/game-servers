#include "pch.h"
#include "Processor/BasicProcessor.h"

// 오프라인 모드·개발 봇(BotServer 링크와 오프라인 시작 요청). 자세히: Docs/offline-mode.html

void BasicProcessor::OnBotLinkOpened(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    if (!body.session || _botRegistry.TryTakeLink(body.session))
    {
        return;
    }
    LOG.Warning(ELogCategory::General, "BotServer 링크가 이미 있어 새 연결을 닫는다")
        .KV("SessionId", body.session->Id()).KV("Remote", body.session->RemoteAddress());
    body.session->Close();
}

void BasicProcessor::OnRecvBotStream(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    const auto result = Common::VisitBotWorldPacket(body.packetId, body.payloadBytes, Core::Overloaded{
        // 같은 링크 레인에서 이름 뒤에 처리되므로 여기 오면 앞 이름은 다 기억했다. 지금 링크에만 답한다(닫힌 연결의 이름은 버렸다).
        [&](const Common::B2WDevBotRegisterDone& packet)
        {
            if (body.session && _botRegistry.GetLink() == body.session)
            {
                Common::TrySendPacket(body.session, Common::W2BDevBotRegistered{.count = packet.count});
                LOG.Info(ELogCategory::General, "개발 봇 이름 등록 확인").KV("Count", packet.count);
            }
        },
        [&](const Common::B2WDevBotRegister& packet)
        {
            if (!body.session || packet.playerName.empty())
            {
                LOG.Warning(ELogCategory::General, "개발 봇 등록을 읽을 수 없어 버림").KV("PayloadSize", body.payloadBytes.size());
                return;
            }
            _botRegistry.AddDevBot(body.session->Id(), packet.playerName, packet.token);
            LOG.Debug(ELogCategory::General, "개발 봇 계정 등록").KV("PlayerName", packet.playerName);
        },
    });
    if (result == Core::EPacketVisit::NotHandled)
    {
        LOG.Warning(ELogCategory::General, "BotServer 링크로 모르는 패킷, 버림")
            .KV("PacketId", std::to_underlying(body.packetId));
    }
    // 등록 끝 알림은 풀지 못하면 조용히 버린다.
    else if (result == Core::EPacketVisit::Malformed && body.packetId == PacketId::B2WDevBotRegister)
    {
        LOG.Warning(ELogCategory::General, "개발 봇 등록을 읽을 수 없어 버림").KV("PayloadSize", body.payloadBytes.size());
    }
}

void BasicProcessor::OnBotLinkClosed(const Core::OwnerId& owner)
{
    const auto dropped = _botRegistry.ClearLink(static_cast<Core::SessionId>(owner.value));
    LOG.Warning(ELogCategory::General, "BotServer 링크가 끊겨 대기 중인 오프라인 토큰을 버림").KV("DroppedTickets", dropped);
}

Common::EErrorCode BasicProcessor::CheckOfflineStart(const PlayerInfo* client,
                                                     const Common::C2WOfflineStart& packet) const
{
    if (!client || !client->IsAuthenticated() || client->IsLeaving() || client->IsDisconnectRequested()
        || !_zoneRegistry->Find(client->GetZoneKey()))
    {
        return EErrorCode::OfflineNotInZone;
    }
    if (client->botKind != Common::EBotKind::None)
    {
        return EErrorCode::OfflineAlreadyBot;
    }
    if (!_botRegistry.GetLink())
    {
        return EErrorCode::OfflineBotServerDown;
    }
    // 하나씩만: 받는 대로 다 보내면 한 사람이 BotServer 자리(offline.max_bots)를 채워 남의 시작이 버려진다.
    // 같은 사람의 시작은 그 사람 레인에서만 오므로 여기서 보고 아래에서 발급하는 사이에 끼어들 것이 없다.
    if (_botRegistry.HasTicket(client->GetPlayerId(), _keepAlive.Now()))
    {
        return EErrorCode::OfflineAlreadyStarted;
    }
    if (packet.waypoints.empty() || packet.waypoints.size() > Common::C2WOfflineStart::kMaxWaypoints)
    {
        return EErrorCode::OfflineInvalidPath;
    }
    if (!_zoneRegistry->ContainsAll(packet.waypoints))
    {
        return EErrorCode::OfflineInvalidPath;
    }
    // 직업 밖 기술을 넘기면 봇이 Zone 에서 매번 거절당하며 사냥하지 못한다.
    if (!packet.attackSkill.IsValid() || !_classSkills.Has(client->characterClass, packet.attackSkill))
    {
        return EErrorCode::OfflineInvalidSkill;
    }
    return EErrorCode::Success;
}

void BasicProcessor::HandleOfflineStart(const Core::Session::SPtr& gatewaySession,
                                        const Core::SessionId clientSessionId, const std::span<const byte> data)
{
    Common::C2WOfflineStart packet{};
    if (!Common::TryFromBytes(packet, data))
    {
        LOG.Warning(ELogCategory::Gateway, "오프라인 시작 요청을 읽을 수 없어 버림").KV("ClientSessionId", clientSessionId);
        return;
    }

    const auto client = _playerManager->Get(clientSessionId);
    auto errorCode = CheckOfflineStart(client.get(), packet);
    if (errorCode == EErrorCode::Success)
    {
        // 링크 닫힘은 링크 레인에서 처리되어 검사 뒤에 링크가 없어지거나 닫혔을 수 있다. 성공을 받은 클라이언트는 접속을 닫으므로
        // 보내지 못했으면 성공이라 답하지 않는다.
        const auto issued = _botRegistry.IssueTicketOnLink(client->GetPlayerId(), client->playerName, _keepAlive.Now());
        if (!issued || !Common::TrySendPacket(issued->link, Common::W2BOfflineStart{
                .playerId = client->GetPlayerId().Value(),
                .playerName = client->playerName,
                .characterClass = client->characterClass,
                .token = issued->token,
                .attackSkill = packet.attackSkill,
                .waypoints = packet.waypoints,
            }))
        {
            _botRegistry.CancelTicket(client->GetPlayerId());
            errorCode = EErrorCode::OfflineBotServerDown;
        }
    }

    if (gatewaySession)
    {
        Common::SendRelay(gatewaySession, PacketId::W2GRelay, clientSessionId,
                          Common::W2COfflineStart{.errorCode = errorCode});
    }
    LOG.Info(ELogCategory::Gateway, "오프라인 모드 시작 요청")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", client ? client->GetPlayerId() : Common::PlayerId{})
        .KV("Waypoints", packet.waypoints.size()).KV("Result", std::to_underlying(errorCode));
}
