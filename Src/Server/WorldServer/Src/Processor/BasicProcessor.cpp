#include "pch.h"
#include "Processor/BasicProcessor.h"
#include "App/WorldPerf.h"

#include "Processor/ProcessorIds.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Packet/OwnerIdPeek.h"

#include "Processor/DbProcessor.h"
#include "Packet/LoginResult.h"
#include "Processor/LoginProcessor.h"
#include "World/EnterZoneFrame.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

BasicProcessor::BasicProcessor(PlayerManager::RwLocked& playerManager, ZoneRegistry::RwLocked& zoneRegistry,
                               LoginProcessor& loginProcessor, const int32_t channelCapacity,
                               const KeepAlivePolicy& keepAlive, BotRegistry& botRegistry,
                               const ClassSkills& classSkills)
    : _playerManager(playerManager)
    , _zoneRegistry(zoneRegistry)
    , _channelCapacity(channelCapacity)
    , _keepAlive(keepAlive)
    , _loginProcessor(loginProcessor)
    , _botRegistry(botRegistry)
    , _classSkills(classSkills)
{
}

namespace
{
    void LeavePopulation(PlayerInfo& player)
    {
        if (player.zonePopulation)
        {
            player.zonePopulation->fetch_sub(1, std::memory_order_relaxed);
            player.zonePopulation.reset();
        }
    }
}

void BasicProcessor::MoveToZone(PlayerInfo& player, const ZoneKey to) const
{
    const auto from = player.GetZoneKey();
    if (from == to)
    {
        return;
    }

    auto joined = _zoneRegistry->JoinPopulation(to);
    LeavePopulation(player);
    player.zonePopulation = std::move(joined);
    player.SetZoneKey(to);
}

void BasicProcessor::ReleaseZone(PlayerInfo& player) const
{
    LeavePopulation(player);
    player.SetZoneKey(ZoneKey{});
}

bool BasicProcessor::IsFromCurrentZone(const PlayerInfo& player, const Core::Session::SPtr& zoneSession) const
{
    const auto current = _zoneRegistry->Find(player.GetZoneKey());
    return current && current->zoneSession == zoneSession;
}

void BasicProcessor::RegistHandler()
{
    Regist(EWorldMsg::OnRecvStream,     &BasicProcessor::OnRecvStream);
    Regist(EWorldMsg::FromClientStream, &BasicProcessor::OnRecvFromClientStream);

    Regist(EWorldMsg::OnRecvZoneStream, &BasicProcessor::OnRecvZoneStream);
    Regist(EWorldMsg::FromZoneStream,   &BasicProcessor::OnFromZoneStream);
    Regist(EWorldMsg::OnZoneLinkClosed, &BasicProcessor::OnZoneLinkClosed);
    Regist(EWorldMsg::OnGatewayLinkClosed, &BasicProcessor::OnGatewayLinkClosed);
    Regist(EWorldMsg::OnBotLinkOpened, &BasicProcessor::OnBotLinkOpened);
    Regist(EWorldMsg::OnRecvBotStream, &BasicProcessor::OnRecvBotStream);
    Regist(EWorldMsg::OnBotLinkClosed, &BasicProcessor::OnBotLinkClosed);

    Regist(EWorldMsg::LoginSuccess,     &BasicProcessor::OnLoginSuccess);
    Regist(EWorldMsg::KeepAliveCandidate, &BasicProcessor::OnKeepAliveCandidate);
    Regist(EWorldMsg::KeepAliveExpired, &BasicProcessor::OnKeepAliveExpired);

    RegisterPackets();
}

// 로그인 뒤에는 존에서 온 일과 게이트웨이에서 온 일이 같은 레인에 모여야 한다(불변 규칙 3).
Core::OwnerId BasicProcessor::OwnerOf(const Core::SessionId clientSessionId) const
{
    const auto playerId = _playerManager->GetPlayerId(clientSessionId);
    if (playerId.IsValid())
    {
        return Core::OwnerId{playerId.Value()};
    }

    return Core::OwnerId{static_cast<int64_t>(clientSessionId)};
}

// ── ② 주인 뽑기 ─────────────────────────────────────────────────────────────
// 게이트웨이가 1대면 이 단계는 BASIC 스레드 하나만 쓰지만, 소켓 스레드를 PlayerManager 잠금 뒤에 세우지 않으려고 여기서 한다.
void BasicProcessor::OnRecvStream(const Core::OwnerId& /*owner*/, const std::shared_ptr<const RecvStreamBody>& body)
{
    const auto split = Common::SplitClientSession(body->payloadBytes);
    if (!split)
    {
        LOG.Warning(ELogCategory::Gateway, "앞 8바이트 세션ID 가 없는 패킷, 버림")
            .KV("PacketId", static_cast<uint16_t>(body->packetId))
            .KV("PayloadSize", body->payloadBytes.size());
        return;
    }
    const auto clientSessionId = static_cast<Core::SessionId>(split->clientSessionId);
    const auto packetId = body->packetId;

    // 접속 목록은 이 링크 레인에서 고친다: 링크 종료(OnGatewayLinkClosed)가 같은 레인이라 이 뒤에 돈다.
    if (packetId == PacketId::G2WClientConnected || packetId == PacketId::G2WClientDisconnected)
    {
        const std::lock_guard lock(_gatewayClientsMutex);
        auto& clients = _gatewayClients[body->session ? body->session->Id() : Core::SessionId{}];
        if (packetId == PacketId::G2WClientConnected)
        {
            clients.insert(clientSessionId);
            if (body->session)
            {
                const std::lock_guard linksLock(_gatewayLinksMutex);
                _gatewayLinks.try_emplace(body->session->Id(), body->session);
            }
        }
        else
        {
            clients.erase(clientSessionId);
        }
    }

    // 주인을 바꿔 스레드를 옮긴다(본문은 복사하지 않고 같은 객체).
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::FromClientStream, GetProcessorId(), OwnerOf(clientSessionId), body);
}

void BasicProcessor::OnRecvZoneStream(const Core::OwnerId& /*owner*/, const std::shared_ptr<const RecvStreamBody>& body)
{
    // 존 등록은 이 링크 레인에서 바로 한다: 해제(OnZoneLinkClosed)와 같은 레인이라 등록이 해제보다 늦게 돌아
    // 끊긴 링크가 되살아나지 않는다.
    // 클라이언트행(Z2WRelay·묶음)도 여기서 바로 넘긴다: 둘이 같은 레인이어야 존이 보낸 순서대로 나간다
    // (입장 통지는 Z2WRelay, 그 뒤 출현은 묶음이다). 사람 레인을 거치지 않아 World 캐시 반영보다 먼저 나갈 수 있다.
    if (body->packetId == PacketId::Z2WZoneRegister || body->packetId == PacketId::Z2WGhostSync
        || body->packetId == PacketId::Z2WRelay)
    {
        DispatchFromZone(body->packetId, body->session, body->payloadBytes);
        return;
    }
    if (body->packetId == PacketId::Z2WClientBundle)
    {
        ForwardClientBundle(body->payloadBytes);
        return;
    }

    std::optional<Core::OwnerId> owner;
    if (body->packetId == PacketId::Z2WPlayerStream)
    {
        if (const auto playerId = Core::PeekOwnerId<int64_t>(body->payloadBytes))
        {
            owner = Core::OwnerId{static_cast<int64_t>(*playerId)};
        }
    }

    if (!owner)
    {
        LOG.Warning(ELogCategory::Zone, "봉투를 읽을 수 없는 패킷, 버림")
            .KV("PacketId", static_cast<uint16_t>(body->packetId))
            .KV("PayloadSize", body->payloadBytes.size());
        return;
    }

    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::FromZoneStream, GetProcessorId(), *owner, body);
}

// ── ③ 콘텐츠 ────────────────────────────────────────────────────────────────
void BasicProcessor::OnRecvFromClientStream(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    // OnRecvStream 이 앞 8바이트를 이미 확인했다.
    if (const auto split = Common::SplitClientSession(body.payloadBytes))
    {
        HandleFromClient(body.session, body.packetId, static_cast<Core::SessionId>(split->clientSessionId),
                         split->data);
    }
}

void BasicProcessor::OnFromZoneStream(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    DispatchFromZone(body.packetId, body.session, body.payloadBytes);
}

void BasicProcessor::OnZoneLinkClosed(const Core::OwnerId& owner)
{
    RemoveZoneLink(static_cast<Core::SessionId>(owner.value));
}

void BasicProcessor::OnGatewayLinkClosed(const Core::OwnerId& owner)
{
    // Gateway 대신 접속 종료를 만든다. 대상은 PlayerManager 가 아니라 이 링크 레인의 접속 목록이다: 접속 통지를
    // 이미 각자의 레인에 넣은 뒤라 같은 주인으로 넣는 종료는 그 뒤에 돌아, 아직 등록 전인 접속도 빠지지 않는다.
    const auto gatewaySessionId = static_cast<Core::SessionId>(owner.value);
    {
        const std::lock_guard linksLock(_gatewayLinksMutex);
        _gatewayLinks.erase(gatewaySessionId);
    }

    std::unordered_set<Core::SessionId> clients;
    {
        const std::lock_guard lock(_gatewayClientsMutex);
        if (const auto found = _gatewayClients.find(gatewaySessionId); found != _gatewayClients.end())
        {
            clients = std::move(found->second);
            _gatewayClients.erase(found);
        }
    }

    for (const auto clientSessionId : clients)
    {
        RecvStreamBody body{};
        body.packetId = PacketId::G2WClientDisconnected;
        body.payloadBytes =
            Common::PrependClientSession(clientSessionId, Common::ToBytes(Common::G2WClientDisconnected{}));

        Core::PushMsg<Core::EProducerType::Basic>(
            EWorldMsg::FromClientStream, GetProcessorId(), OwnerOf(clientSessionId), std::move(body));
    }

    LOG.Warning(ELogCategory::Gateway, "Gateway 연결 종료, 소속 접속자를 정리한다")
        .KV("GatewaySessionId", gatewaySessionId).KV("Players", clients.size());
}

void BasicProcessor::RegisterPackets()
{
    _gatewayStreamDispatcher.Register(this, &BasicProcessor::HandleClientConnected);
    _gatewayStreamDispatcher.Register(this, &BasicProcessor::HandleClientDisconnected);

    _zoneDispatcher.Register(this, &BasicProcessor::HandleZoneRegister);
    _zoneDispatcher.Register(this, &BasicProcessor::HandleForwardToWorld);
    _zoneDispatcher.Register(this, &BasicProcessor::HandleGhostSync);
    _zoneDispatcher.Register(this, &BasicProcessor::HandleFromZonePlayer);
    _zoneStreamDispatcher.Register(this, &BasicProcessor::HandleZoneTransfer);
    _zoneStreamDispatcher.Register(this, &BasicProcessor::HandleUnitOfWorkStream);
    _zoneStreamDispatcher.Register(this, &BasicProcessor::HandleLeaveZoneDone);
}

void BasicProcessor::DispatchFromZone(const PacketId packetId, const Core::Session::SPtr& zoneSession,
                                     const std::span<const byte> payloadBytes)
{
    _zoneDispatcher.Dispatch(packetId, zoneSession, payloadBytes);
}

void BasicProcessor::RemoveZoneLink(const Core::SessionId zoneSessionId)
{
    const auto promotedKeys = _zoneRegistry.WLock()->RemoveBySession(zoneSessionId);
    LOG.Info(ELogCategory::Zone, "Zone 연결 종료").KV("SessionId", zoneSessionId);
    for (const auto& key : promotedKeys)
    {
        LOG.Info(ELogCategory::Zone, "대기하던 존 등록을 올림").KV("ZoneId", key.zoneId).KV("Channel", key.channel);
    }

    // 존이 사라진 퇴장 대기자는 퇴장 완료를 대신 만든다(아니면 캐시가 영영 남는다). 바로 지우지 않고 그 사람 레인에 넣는다:
    // 이 링크로 먼저 받아 줄 선 UnitOfWork 가 먼저 반영돼야 한다.
    // 대기에서 올라온 키는 등록이 있어도 새 프로세스라 옛 존의 퇴장 완료가 오지 않는다.
    // Snapshot 을 지역 변수로 먼저 받는다: 범위 for 의 초기식에 두면 읽기 잠금이 반복 내내 살 수 있다.
    const auto players = _playerManager->Snapshot();
    for (const auto& player : players)
    {
        if (!player->IsLeaving()
            || (!std::ranges::contains(promotedKeys, player->GetZoneKey())
                && _zoneRegistry->Find(player->GetZoneKey())))
        {
            continue;
        }

        const auto playerId = player->GetPlayerId();
        RecvStreamBody body{};
        body.packetId = PacketId::Z2WPlayerStream;
        body.payloadBytes = Common::WrapPlayerStream(
            playerId.Value(), static_cast<uint64_t>(player->clientSessionId),
            static_cast<uint16_t>(PacketId::Z2WLeaveZoneDone),
            Common::ToBytes(Common::Z2WLeaveZoneDone{.zoneId = player->GetZoneId()}));

        Core::PushMsg<Core::EProducerType::Basic>(
            EWorldMsg::FromZoneStream, GetProcessorId(), Core::OwnerId{playerId.Value()}, std::move(body));
    }
}

void BasicProcessor::HandleClientConnected(const GatewayStreamContext& context,
                                          const Common::G2WClientConnected& /*packet*/)
{
    const auto clientSessionId = context.clientSessionId;
    const auto& gatewaySession = context.gatewaySession;

    // 등록만 한다(존 입장은 로그인 성공 때). 무패킷 시간 초과는 로그인 전에도 이 접속 시각부터 센다.
    const auto connectedAt = _keepAlive.Now();
    _playerManager.WLock()->Add(clientSessionId, gatewaySession, connectedAt);

    LOG.Info(ELogCategory::Gateway, "클라이언트 접속, 로그인 대기")
        .KV("ClientSessionId", clientSessionId);
}

void BasicProcessor::HandleClientDisconnected(const GatewayStreamContext& context,
                                             const Common::G2WClientDisconnected& /*packet*/)
{
    const auto clientSessionId = context.clientSessionId;

    const auto client = _playerManager->Get(clientSessionId);
    if (!client)
    {
        return;
    }

    // 존 배정(CompleteLogin)과 겹치지 않게 판단과 전송을 쥔다(PlayerInfo::LockZoneEntry 주석).
    const auto zoneEntryLock = client->LockZoneEntry();
    client->BeginLeaving();

    // 존에 들어간 적이 없으면(로그인 전·로그인 중) 기다릴 변경이 없어 바로 지운다.
    const auto zoneLink = client->IsAuthenticated() ? _zoneRegistry->Find(client->GetZoneKey())
                                                    : std::optional<ZoneInfo>{};
    if (!zoneLink)
    {
        ReleaseZone(*client);
        _playerManager.WLock()->Remove(clientSessionId);
        LOG.Info(ELogCategory::Gateway, "클라이언트 접속 종료").KV("ClientSessionId", clientSessionId);
        return;
    }

    // 두 단계 퇴장: 캐시는 남긴다. 종료(Gateway 링크)와 직전 UnitOfWork(Zone 링크)는 도착 순서가 보장되지 않아,
    // 여기서 지우면 늦게 온 UnitOfWork 가 버려진다. 존의 퇴장 완료(HandleLeaveZoneDone)가 지운다.
    client->leaveZoneSessionId = zoneLink->zoneSession->Id();
    Common::SendPlayerStream(zoneLink->zoneSession, PacketId::W2ZPlayerStream, client->GetPlayerId(),
                             clientSessionId,
                             Common::W2ZLeaveZone{.reason = Common::ELeaveReason::Disconnect});

    LOG.Info(ELogCategory::Gateway, "클라이언트 접속 종료, 존의 퇴장 완료를 기다림")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", client->GetPlayerId());
}

void BasicProcessor::HandleFromZonePlayer(const Core::Session::SPtr& zoneSession,
                                         const Common::Z2WPlayerStream& packet)
{
    const ZoneStreamContext context{
        .zoneSession = zoneSession,
        .playerId = Common::PlayerId{packet.envelope.playerId},
        .clientSessionId = static_cast<Core::SessionId>(packet.envelope.clientSessionId),
    };
    const auto innerPacketId = static_cast<PacketId>(packet.envelope.innerPacketId);

    // C2Z 면 존이 처리하지 못하고 되돌린 요청이다.
    if (Common::DirectionOf(innerPacketId) == Common::EPacketDirection::C2Z)
    {
        BounceToCurrentZone(context, innerPacketId, packet.innerPayloadBytes);
        return;
    }

    _zoneStreamDispatcher.Dispatch(innerPacketId, context, packet.innerPayloadBytes);
}

void BasicProcessor::BounceToCurrentZone(const ZoneStreamContext& context, const PacketId innerPacketId,
                                         const std::span<const byte> innerPayloadBytes)
{
    // 같은 링크로 먼저 온 이동 요청 뒤에 같은 레인에서 돌므로 여기서 보는 zoneId 는 이동이 끝난 뒤의 존이다.
    const auto playerId = context.playerId;
    const auto player = _playerManager->Get(playerId);
    if (!player || player->IsLeaving() || player->clientSessionId != context.clientSessionId)
    {
        LOG.Info(ELogCategory::Zone, "되돌아온 요청의 주인이 접속 중이 아니라 버림").KV("PlayerId", playerId);
        return;
    }

    const auto zoneLink = _zoneRegistry->Find(player->GetZoneKey());
    if (!zoneLink)
    {
        LOG.Warning(ELogCategory::Zone, "되돌아온 요청을 넣을 존 링크가 없어 버림")
            .KV("PlayerId", playerId).KV("ZoneId", player->GetZoneId());
        return;
    }

    LOG.Debug(ELogCategory::Zone, "되돌아온 요청을 지금 존으로 다시 넣음")
        .KV("PlayerId", playerId).KV("ZoneId", player->GetZoneId());
    Common::SendPlayerStream(zoneLink->zoneSession, PacketId::W2ZPlayerStream, playerId, context.clientSessionId,
                             innerPacketId, innerPayloadBytes);
}

void BasicProcessor::HandleLeaveZoneDone(const ZoneStreamContext& context, const Common::Z2WLeaveZoneDone& packet)
{
    const auto clientSessionId = context.clientSessionId;
    const auto player = _playerManager->Get(clientSessionId);
    if (!player)
    {
        return;
    }

    // 접속 종료는 로그인 확정 뒤에도 clientSessionId 레인에서 돌 수 있어(PlayerInfo::LockZoneEntry 주석) 판정과 정리를 쥔다:
    // 아니면 그 종료의 정리·leaveZoneSessionId 쓰기와 겹친다. 판정이 잠금 안이라 먼저 끝난 정리(존 키가 비워짐)도 여기서 걸러진다.
    const auto zoneEntryLock = player->LockZoneEntry();

    // 핸드오프로 떠난 존도 퇴장 완료를 보내므로 지금 존·채널의 응답만 받는다.
    if (!player->IsLeaving() || player->GetPlayerId() != context.playerId ||
        player->GetZoneId() != packet.zoneId)
    {
        return;
    }
    const auto current = _zoneRegistry->Find(player->GetZoneKey());
    if (context.zoneSession && current && current->zoneSession != context.zoneSession)
    {
        return;
    }
    // RemoveZoneLink 가 대신 만든 응답(연결 없음)은 퇴장 지시를 받은 연결이 빠졌을 때만 받는다: 대기에서 올라온 새 연결로
    // 그 뒤에 들어갔다 끊긴 사람도 훑기에 걸리지만, 그 사람은 새 연결의 진짜 퇴장 완료(앞에 UnitOfWork)를 기다려야 한다.
    if (!context.zoneSession && current && current->zoneSession->Id() == player->leaveZoneSessionId)
    {
        return;
    }

    ReleaseZone(*player);
    _playerManager.WLock()->Remove(clientSessionId);
    LOG.Info(ELogCategory::Gateway, "퇴장 완료, 캐시를 지움")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", context.playerId);
}

void BasicProcessor::HandleFromClient(const Core::Session::SPtr& gatewaySession, const PacketId packetId,
                                     const Core::SessionId clientSessionId, const std::span<const byte> data)
{
    // G2W 대역은 Gateway 가 직접 실은 것이다(클라이언트가 실으면 Gateway 가 거른다).
    if (Common::DirectionOf(packetId) == Common::EPacketDirection::G2W)
    {
        _gatewayStreamDispatcher.Dispatch(
            packetId,
            GatewayStreamContext{.gatewaySession = gatewaySession, .clientSessionId = clientSessionId},
            data);
        return;
    }

    // Gateway 가 이미 걸렀지만 그 홉을 안 거친 경로(직접 접속 테스트 등)가 있어 여기서도 본다.
    if (!Common::IsClientPacket(std::to_underlying(packetId)))
    {
        LOG.Warning(ELogCategory::Gateway, "클라이언트가 보내는 대역이 아닌 패킷, 버림")
            .KV("ClientSessionId", clientSessionId)
            .KV("PacketId", std::to_underlying(packetId));
        return;
    }

    const auto client = _playerManager->Get(clientSessionId);

    // 무패킷 시간 초과의 시각: 클라이언트 패킷은 무엇이든 여기를 지나므로 존 안에서 움직이는 사람은 ping 없이도 안 끊긴다.
    if (client)
    {
        client->TouchReceive(_keepAlive.Now());
    }

    // ping 은 응답하지 않는다(왕복 시간은 존 안의 C2ZEcho 가 잰다).
    if (packetId == PacketId::C2WPing)
    {
        return;
    }

    // 존 안의 사람이 보내는 C2W 라 로그인 처리기가 아니라 여기서(존 등록부를 본다).
    if (packetId == PacketId::C2WOfflineStart)
    {
        HandleOfflineStart(gatewaySession, clientSessionId, data);
        return;
    }

    if (Common::DirectionOf(packetId) == Common::EPacketDirection::C2W)
    {
        // 메시지로 돌리지 않고 같은 레인에서 잇는다(돌리면 홉과 페이로드 복사가 하나씩 는다).
        _loginProcessor.HandleClientPacket(gatewaySession, clientSessionId, packetId, data);
        return;
    }

    if (!client)
    {
        return;
    }

    // 존에서도 어차피 버려지지만 인증 판정을 World 한 곳에 둔다.
    if (!client->IsAuthenticated())
    {
        LOG.Warning(ELogCategory::Gateway, "로그인 전 게임 패킷, 버림")
            .KV("ClientSessionId", clientSessionId)
            .KV("PacketId", std::to_underlying(packetId));
        return;
    }

    const auto zoneLink = _zoneRegistry->Find(client->GetZoneKey());
    if (!zoneLink)
    {
        return;
    }

    // 존의 BASIC 레인은 주인이 playerId 라 봉투를 다시 씌워 싣는다.
    Common::SendPlayerStream(zoneLink->zoneSession, PacketId::W2ZPlayerStream, client->GetPlayerId(),
                             clientSessionId, packetId, data);
}

void BasicProcessor::HandleZoneRegister(const Core::Session::SPtr& zoneSession,
                                       const Common::Z2WZoneRegister& registerPacket)
{
    if (registerPacket.channel.Value() == 0)
    {
        LOG.Error(ELogCategory::Zone, "채널 0으로 등록하려는 존, 거절").KV("ZoneId", registerPacket.zoneId);
        return;
    }

    const auto added = _zoneRegistry.WLock()->Add(ZoneKey{registerPacket.zoneId, registerPacket.channel}, zoneSession,
                                                  registerPacket.xMin, registerPacket.xMax,
                                                  registerPacket.yMin, registerPacket.yMax);
    if (!added)
    {
        // 닫는다: Zone 은 등록을 다시 보내지 않아 열어 둬도 쓸 데가 없다. 이 연결이 쥔 다른 등록·대기는 끊김 처리(RemoveBySession)가 지운다.
        LOG.Error(ELogCategory::Zone, "존 등록 거절, 그 연결을 닫는다")
            .KV("ZoneId", registerPacket.zoneId).KV("Channel", registerPacket.channel).KV("Reason", added.error())
            .KV("SessionId", zoneSession->Id()).KV("Remote", zoneSession->RemoteAddress())
            .KV("XMin", registerPacket.xMin).KV("XMax", registerPacket.xMax)
            .KV("YMin", registerPacket.yMin).KV("YMax", registerPacket.yMax);
        zoneSession->Close();
        return;
    }
    if (*added == ZoneRegistry::EAddResult::Waiting)
    {
        // 열어 둔다: 앞 연결의 끊김이 아직 처리되지 않았을 수 있다. 앞 연결이 빠지면 RemoveZoneLink 가 올린다.
        LOG.Warning(ELogCategory::Zone, "같은 존·채널을 다른 연결이 쥐고 있어 대기에 둔다")
            .KV("ZoneId", registerPacket.zoneId).KV("Channel", registerPacket.channel)
            .KV("SessionId", zoneSession->Id()).KV("Remote", zoneSession->RemoteAddress());
        return;
    }

    LOG.Info(ELogCategory::Zone, "Zone 등록")
        .KV("ZoneId", registerPacket.zoneId).KV("Channel", registerPacket.channel)
        .KV("XMin", registerPacket.xMin).KV("XMax", registerPacket.xMax)
        .KV("YMin", registerPacket.yMin).KV("YMax", registerPacket.yMax);
}

void BasicProcessor::HandleForwardToWorld(const Core::Session::SPtr& /*zoneSession*/,
                                         const Common::Z2WRelay& packet)
{
    const auto client = _playerManager->Get(packet.envelope.clientSessionId);
    if (!client || !client->gatewaySession)
    {
        return;
    }

    client->gatewaySession->SendPacket(PacketId::W2GRelay, packet.rawBytes);
    WorldPerf::Instance().AddRelay(1, packet.rawBytes.size());
}

void BasicProcessor::ForwardClientBundle(const std::span<const byte> payloadBytes)
{
    const auto gatewayLinkId = Common::PeekClientBundleLink(payloadBytes);
    if (!gatewayLinkId)
    {
        LOG.Warning(ELogCategory::Zone, "묶음 머리를 읽을 수 없는 패킷, 버림").KV("PayloadSize", payloadBytes.size());
        return;
    }

    Core::Session::SPtr gatewaySession;
    {
        const std::lock_guard lock(_gatewayLinksMutex);
        if (const auto found = _gatewayLinks.find(static_cast<Core::SessionId>(*gatewayLinkId));
            found != _gatewayLinks.end())
        {
            gatewaySession = found->second;
        }
    }
    const auto records = payloadBytes.subspan(Common::kClientBundleLinkBytes);
    if (!gatewaySession)
    {
        DropClientBundle(*gatewayLinkId, records);
        return;
    }

    gatewaySession->SendPacket(PacketId::W2GClientBundle, records);
    if (WorldPerf::Instance().IsEnabled())
    {
        uint32_t count{};
        std::memcpy(&count, records.data(), sizeof(count));
        WorldPerf::Instance().AddRelay(count, records.size());
    }
}

void BasicProcessor::DropClientBundle(const uint64_t gatewayLinkId, const std::span<const byte> records)
{
    uint32_t count{};
    std::memcpy(&count, records.data(), sizeof(count));
    WorldPerf::Instance().AddDroppedBundle(count);

    // 끊긴 직후라면 정상 경합(그 접속들은 링크 종료 정리로 떠나는 중)이지만, 계속 찍히면 존이 틀린 링크 번호를 싣고 있다.
    _droppedBundlesSinceLog.fetch_add(1, std::memory_order_relaxed);
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    int64_t due = _nextDropLogNs.load(std::memory_order_relaxed);
    if (now < due
        || !_nextDropLogNs.compare_exchange_strong(due, now + std::chrono::nanoseconds{std::chrono::seconds{1}}.count(),
                                                   std::memory_order_relaxed))
    {
        return;
    }
    LOG.Warning(ELogCategory::Zone, "모르는 Gateway 링크의 묶음, 버림")
        .KV("GatewayLinkId", gatewayLinkId).KV("Records", count)
        .KV("DroppedSinceLastLog", _droppedBundlesSinceLog.exchange(0, std::memory_order_relaxed));
}

void BasicProcessor::HandleGhostSync(const Core::Session::SPtr& zoneSession, const Common::Z2WGhostSync& sync)
{
    // 보낸 연결이 그 존·채널의 주인일 때만 넘긴다: 남의 번호로 보낸 조각은 받는 쪽에서 가를 수 없다.
    const ZoneKey source{sync.zoneId, sync.channel};
    // 대상은 세션을 복사해 받았다: 보내기는 표 잠금 밖에서.
    const auto targets = _zoneRegistry->FindGhostTargetsFrom(source, zoneSession);

    // 고를 것이 없어도 보낸다(FilterGhostSyncFor 주석).
    for (const auto& target : targets)
    {
        if (target.zoneSession)
        {
            Common::SendPacket(target.zoneSession, Common::FilterGhostSyncFor(sync, target.rect, target.key.zoneId));
        }
    }
}

void BasicProcessor::HandleZoneTransfer(const ZoneStreamContext& context, const Common::Z2WZoneTransfer& transfer)
{
    const auto player = _playerManager->Get(context.clientSessionId);

    // 판정부터 옮기기까지 쥔다: 접속 종료가 clientSessionId 레인에서 돌 수 있어(PlayerInfo::LockZoneEntry 주석), 판정 뒤 존 링크가
    // 끊기면 그 종료가 사람을 지운 뒤 이동이 새 존에 넣는다(새 존 인원이 남고 퇴장 지시가 안 간다).
    const auto zoneEntryLock = player ? player->LockZoneEntry() : std::unique_lock<std::mutex>{};

    // 지금 그 존에 있는 그 사람의 요청만 받는다: 끊긴 뒤(퇴장 지시는 이미 지금 존으로 나감) 늦게 온 요청을 받으면
    // 대상 존에 빈 모델의 Player 가 영영 남는다. 이미 처리한 이동의 늦은 사본도 zoneId 가 달라 걸러진다.
    if (!player || player->IsLeaving() || player->GetPlayerId() != context.playerId ||
        player->GetZoneId() != transfer.zoneId || !IsFromCurrentZone(*player, context.zoneSession))
    {
        LOG.Warning(ELogCategory::Zone, "현재 위치와 맞지 않는 존 이동 요청, 버림")
            .KV("ClientSessionId", context.clientSessionId).KV("PlayerId", context.playerId)
            .KV("FromZoneId", transfer.zoneId);
        return;
    }

    player->moveRejects = transfer.moveRejects;

    const auto sourceKey = player->GetZoneKey();
    const auto targetZoneId = _zoneRegistry->FindZoneContaining(transfer.x, transfer.y);
    if (!targetZoneId)
    {
        // 보낸 존은 존 이동 잠금을 건 채 기다리므로 그냥 return 하면 경계에 영영 갇힌다. 원래 존으로 되돌린다.
        ReturnToSourceZone(*player, transfer);
        return;
    }

    // 채널은 지금 번호를 먼저 본다: 같이 다니던 사람들이 존을 넘을 때마다 흩어지지 않게.
    const auto targetChannel = _zoneRegistry->PickChannel(*targetZoneId, sourceKey.channel, _channelCapacity);
    const ZoneKey targetKey{*targetZoneId, targetChannel.value_or(Common::ChannelId{})};
    const auto targetZoneLink = targetChannel ? _zoneRegistry->Find(targetKey) : std::optional<ZoneInfo>{};
    if (!targetZoneLink)
    {
        // 그냥 돌아가면 보낸 존의 이동 잠금이 풀리지 않는다.
        ReturnToSourceZone(*player, transfer);
        return;
    }

    // 떠난 존에 퇴장을 알린다: 없으면 떠난 존에 Player·우편함이 유령으로 남아 만료 스윕이 같은 우편을 한 번 더 지운다.
    // 존마다 World 링크가 따로라(ZoneApp) 같은 프로세스 안 이동도 이 경로를 탄다.
    const auto sourceZoneLink = _zoneRegistry->Find(sourceKey);
    if (sourceZoneLink && sourceZoneLink->zoneSession != targetZoneLink->zoneSession)
    {
        Common::SendPlayerStream(sourceZoneLink->zoneSession, PacketId::W2ZPlayerStream, context.playerId,
                                 context.clientSessionId,
                                 Common::W2ZLeaveZone{.reason = Common::ELeaveReason::Handoff});
    }

    // 표가 아니라 그 사람을 고치므로 표 쓰기 잠금이 필요 없다(다른 레인의 접속 종료와는 위 LockZoneEntry 가 가른다).
    MoveToZone(*player, targetKey);

    const Common::W2ZEnterZoneHead enterZone = Common::ToEnterZoneHead(transfer, *targetZoneId);

    // 요청 전에 보낸 변경은 같은 링크·같은 레인이라 이미 캐시에 있다. 요청 뒤에는 존 이동 잠금이 선 채
    // 콘텐츠 잠금이 변경을 막아(Unit::LockContentShared) 이 스냅샷이 마지막 상태다.
    SendEnterZone(targetZoneLink->zoneSession, *player, enterZone);

    LOG.Info(ELogCategory::Zone, "존 핸드오프(라우팅 테이블만 교체, 클라이언트 재접속 없음)")
        .KV("ClientSessionId", context.clientSessionId).KV("ToZoneId", *targetZoneId)
        .KV("FromChannel", sourceKey.channel).KV("ToChannel", targetKey.channel)
        .KV("X", enterZone.x).KV("Y", enterZone.y);
}

void BasicProcessor::OnLoginSuccess(const Core::OwnerId& /*owner*/, const LoginSuccessBody& body)
{
    CompleteLogin(Common::PlayerId{body.playerId});
}

void BasicProcessor::OnKeepAliveCandidate(const Core::OwnerId& /*owner*/, const KeepAliveExpiredBody& body)
{
    // Gateway 단계 레인을 거쳐야 먼저 줄 선 그 사람의 패킷을 앞지르지 않는다. 주인은 TIMER 가 고를 때 정한 값이라
    // 그 사이 로그인이 끝났으면 받는 쪽이 "인증됨"으로 거른다(다음 검사가 playerId 레인으로 넣는다).
    Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveExpired, GetProcessorId(), body.owner, body);
}

void BasicProcessor::OnKeepAliveExpired(const Core::OwnerId& owner, const KeepAliveExpiredBody& body)
{
    // 판정을 이 레인에서 다시 한다: TIMER 가 고른 뒤 패킷이 왔거나 끊겼거나 같은 계정이 다시 들어왔을 수 있다.
    // 고를 때의 접속(clientSessionId)으로 찾는다: playerId 로 찾으면 재로그인 뒤 남은 옛 접속을 못 끊는다.
    // 로그인 전 후보는 인증됨(이제 playerId 레인 몫)·DB 왕복 중(결말에서 시각을 다시 센다)이면 거른다.
    // 로그인 뒤 후보는 찾은 접속의 playerId 가 이 레인 주인일 때만 본다(그 레인 전용 값을 읽는 자리라서).
    // 전제: isLoginInProgress 가 꺼져 있으면 인증을 세울 DB 왕복이 없어 그 사이 인증이 바뀌지 않는다.
    const auto now = _keepAlive.Now();
    const auto player = _playerManager->Get(body.clientSessionId);
    if (!player || player->IsDisconnectRequested() || !player->gatewaySession || !_keepAlive.IsExpired(*player, now))
    {
        return;
    }
    if (body.isBeforeLogin ? (player->IsAuthenticated() || player->isLoginInProgress)
                         : player->GetPlayerId().Value() != owner.value)
    {
        return;
    }

    // 정리는 여기서 하지 않는다: 닫힌 뒤 오는 G2WClientDisconnected 가 평소 두 단계 퇴장을 탄다.
    // 끊기 표시는 같은 계정의 새 로그인(DB 레인)도 세우므로 exchange 결과로 정한다 -- 진 쪽은 보내지 않는다.
    if (!player->TryMarkDisconnectRequested())
    {
        return;
    }
    Common::SendPacket(player->gatewaySession,
                       Common::W2GDisconnectClient{.clientSessionId = static_cast<uint64_t>(body.clientSessionId)});

    LOG.Warning(ELogCategory::Gateway, "클라이언트 무패킷 시간 초과, Gateway 에 끊기를 지시한다")
        .KV("ClientSessionId", body.clientSessionId).KV("PlayerId", player->GetPlayerId())
        .KV("BeforeLogin", body.isBeforeLogin)
        .KV("SilentMs", std::chrono::duration_cast<std::chrono::milliseconds>(now - player->GetLastReceive()).count())
        .KV("TimeoutMs", _keepAlive.Settings().timeout.count());
}

void BasicProcessor::CompleteLogin(const Common::PlayerId playerId)
{
    // playerId 로 색인된 사람은 CompleteAuth 를 통과한 사람뿐이라 이 조회가 곧 인증 확인이다.
    const auto player = _playerManager->Get(playerId);
    if (!player)
    {
        LOG.Info(ELogCategory::Gateway, "존 배정 직전에 접속이 끊겼다").KV("PlayerId", playerId);
        return;
    }

    const auto clientSessionId = player->clientSessionId;

    // 접속 종료와 겹치지 않게 입장 전송까지 쥔다(PlayerInfo::LockZoneEntry 주석).
    const auto zoneEntryLock = player->LockZoneEntry();
    if (player->IsLeaving())
    {
        LOG.Info(ELogCategory::Gateway, "존 배정 직전에 접속이 끊겼다").KV("PlayerId", playerId);
        return;
    }

    // 인증이 이미 서 있어 존이 없어도 로그인 실패가 아니다(LoginNoZoneAvailable 에 playerId·이름을 싣는다).
    // 채널은 1번부터 채운다: 정원 안이면 1채널에 모아 서로 보이게.
    const auto entry = _zoneRegistry->FindEntryPoint();
    const auto channel = entry ? _zoneRegistry->PickChannel(entry->zoneId, Common::kFirstChannel, _channelCapacity)
                               : std::optional<Common::ChannelId>{};
    const ZoneKey entryKey{entry ? entry->zoneId : Common::ZoneId{}, channel.value_or(Common::ChannelId{})};
    const auto zoneLink = channel ? _zoneRegistry->Find(entryKey) : std::optional<ZoneInfo>{};
    if (!entry || !zoneLink)
    {
        LOG.Warning(ELogCategory::Zone, "입장시킬 존이 아직 연결되지 않음")
            .KV("ClientSessionId", clientSessionId).KV("PlayerId", playerId);
        SendLoginResult(player->gatewaySession, clientSessionId, EErrorCode::LoginNoZoneAvailable,
                        playerId.Value(), player->playerName, player->characterClass, player->levelCache.Get());
        return;
    }

    MoveToZone(*player, entryKey);

    // 무패킷 시간 초과는 로그인이 끝난 이 순간부터 센다 -- 로그인 패킷 시각부터 세면 DB 가 느릴 때 들어가자마자 끊긴다.
    player->TouchReceive(_keepAlive.Now());

    // 결과를 먼저 보낸다: 클라이언트가 로딩 화면으로 넘어간 뒤 입장 통지를 받아야 화면이 넘어간다.
    SendLoginResult(player->gatewaySession, clientSessionId, EErrorCode::Success, playerId.Value(),
                    player->playerName, player->characterClass, player->levelCache.Get());

    SendEnterZone(zoneLink->zoneSession, *player, Common::W2ZEnterZoneHead{
        .zoneId = entry->zoneId,
        .x = entry->x,
        .y = entry->y,
    });

    LOG.Info(ELogCategory::Gateway, "로그인 성공, 입장 존 배정")
        .KV("ClientSessionId", clientSessionId).KV("PlayerName", player->playerName)
        .KV("PlayerId", playerId).KV("Class", Common::ClassKeyOf(player->characterClass))
        .KV("Level", player->levelCache.Get().level).KV("Exp", player->levelCache.Get().exp)
        .KV("ZoneId", entry->zoneId).KV("Channel", entryKey.channel)
        .KV("X", entry->x).KV("Y", entry->y);
}

void BasicProcessor::SendEnterZone(const Core::Session::SPtr& zoneSession, const PlayerInfo& player,
                                   const Common::W2ZEnterZoneHead& enterZone) const
{
    Common::W2ZEnterZone packet{
        .head = enterZone,
        .gatewayLinkId = player.gatewaySession ? static_cast<uint64_t>(player.gatewaySession->Id()) : 0,
    };

    // 전제: 캐시가 없는 사람은 부르는 쪽이 걸렀다(빈 몸으로 보내면 대상 존에 빈 모델의 Player 가 생긴다).
    player.OutEnterZone(packet);
    FitMailsInFrame(packet, player.clientSessionId);

    Common::SendPlayerStream(zoneSession, PacketId::W2ZPlayerStream, player.GetPlayerId(), player.clientSessionId,
                             packet);
}

void BasicProcessor::ReturnToSourceZone(PlayerInfo& player, Common::Z2WZoneTransfer transfer)
{
    const auto sourceZoneLink = _zoneRegistry->Find(player.GetZoneKey());
    if (!sourceZoneLink)
    {
        // 클라이언트는 연결된 채 어느 존에도 없게 되므로 원인을 남긴다.
        LOG.Warning(ELogCategory::Zone, "이동 대상 존도 원래 존도 없어 플레이어를 되돌릴 수 없음")
            .KV("ClientSessionId", player.clientSessionId)
            .KV("FromZoneId", transfer.zoneId).KV("X", transfer.x).KV("Y", transfer.y);
        return;
    }

    // xMax/yMax 는 배타적 경계라 그대로 쓰면 다시 "구간 밖"이다.
    constexpr float kEpsilon = 0.001f;
    transfer.x = std::clamp(transfer.x, sourceZoneLink->xMin, sourceZoneLink->xMax - kEpsilon);
    transfer.y = std::clamp(transfer.y, sourceZoneLink->yMin, sourceZoneLink->yMax - kEpsilon);

    const Common::W2ZEnterZoneHead enterZone = Common::ToEnterZoneHead(transfer, transfer.zoneId);

    SendEnterZone(sourceZoneLink->zoneSession, player, enterZone);

    LOG.Warning(ELogCategory::Zone, "이동 대상 존이 없어 원래 존으로 되돌림(월드 경계 밖)")
        .KV("ClientSessionId", player.clientSessionId).KV("ZoneId", enterZone.zoneId)
        .KV("X", enterZone.x).KV("Y", enterZone.y);
}

void BasicProcessor::HandleUnitOfWorkStream(const ZoneStreamContext& context,
                                           const Common::Z2WUnitOfWorkStream& packet)
{
    // 캐시를 고치므로 BASIC 레인(주인 playerId)에서 접속 종료와 차례로 돈다. 링크 사이 순서는 두 단계 퇴장이 지킨다.
    // 스트림 해석은 디스패치 앞에서 끝나 잘린 스트림은 오지 않는다: 트랜잭션 중간에 빠져나갈 길이 없다.
    const auto playerId = context.playerId;

    // 신뢰 경계: 표에는 로그인이 확정한 사람만 있어, 이 조회가 존이 보낸 playerId(DB 키)의 검증이다.
    const auto player = _playerManager->Get(playerId);
    if (!player)
    {
        LOG.Error(ELogCategory::Db, "UnitOfWork 스트림의 플레이어를 찾을 수 없어 버린다")
            .KV("PlayerId", playerId).KV("RequestId", packet.requestId)
            .KV("TaskCount", packet.tasks.size());
        return;
    }

    // 반영 전에 전부 검사해 하나라도 어긋나면 스트림 전체를 버린다: 일부만 반영하면 어디에도 없던 상태가 생긴다.
    // 버린 뒤 캐시·DB 는 옛 값에 머물러 IsUnitOfWorkValid 의 로그가 유일한 단서다.
    if (!player->IsUnitOfWorkValid(packet))
    {
        return;
    }

    // UnitOfWork 하나 = 트랜잭션 하나: 모델 두 개에 걸친 변경(우편 지급 + 골드 차감)이 반쪽만 남지 않게.
    // DB 레인 주인이 playerId 라 재접속으로 세션이 바뀌어도 한 사람의 쓰기가 도착 순서대로 직렬화된다.
    std::vector<Core::DbCommand> commands;

    player->ApplyUnitOfWork(packet, commands);

    // 결과를 기다리지 않는다(메모리가 권위, DbProcessor.cpp 주석).
    DbProcessor::Execute(static_cast<uint64_t>(playerId.Value()), std::move(commands), true, {});
}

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
                Common::SendPacket(body.session, Common::W2BDevBotRegistered{.count = packet.count});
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
    if (!Common::FromBytes(packet, data))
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
        if (!issued || !Common::SendPacket(issued->link, Common::W2BOfflineStart{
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
