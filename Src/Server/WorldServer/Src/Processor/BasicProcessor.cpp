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
#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

BasicProcessor::BasicProcessor(PlayerManager::RwLocked& playerManager, ZoneRegistry::RwLocked& zoneRegistry,
                               LoginProcessor& loginProcessor, const int32_t channelCapacity,
                               const KeepAlivePolicy& keepAlive)
    : _playerManager(playerManager)
    , _zoneRegistry(zoneRegistry)
    , _channelCapacity(channelCapacity)
    , _keepAlive(keepAlive)
    , _loginProcessor(loginProcessor)
{
}

void BasicProcessor::MoveToZone(PlayerInfo& player, const ZoneKey to) const
{
    const auto from = player.GetZoneKey();
    if (from == to)
    {
        return;
    }

    _zoneRegistry->MovePopulation(from, to);
    player.SetZoneKey(to);
}

void BasicProcessor::ReleaseZone(PlayerInfo& player) const
{
    _zoneRegistry->AddPopulation(player.GetZoneKey(), -1);
    player.SetZoneKey(ZoneKey{});
}

bool BasicProcessor::IsFromCurrentZone(const PlayerInfo& player, const Core::Session::SPtr& zoneSession) const
{
    const auto current = _zoneRegistry->Find(player.GetZoneKey());
    return current && current->zoneSession == zoneSession;
}

// AddProcessor가 기동 때 한 번 부른다. **레인 사이 메시지**를 여기 등록하고, 그 안에서
// 실제 클라/존 패킷을 어떻게 나눌지는 아래 PacketDispatcher 두 개가 맡는다.
void BasicProcessor::RegistHandler()
{
    Regist(EWorldMsg::OnRecvStream,     &BasicProcessor::OnRecvStream);
    Regist(EWorldMsg::FromClientStream, &BasicProcessor::OnRecvFromClientStream);

    Regist(EWorldMsg::OnRecvZoneStream, &BasicProcessor::OnRecvZoneStream);
    Regist(EWorldMsg::FromZoneStream,   &BasicProcessor::OnFromZoneStream);
    Regist(EWorldMsg::OnZoneLinkClosed, &BasicProcessor::OnZoneLinkClosed);
    Regist(EWorldMsg::OnGatewayLinkClosed, &BasicProcessor::OnGatewayLinkClosed);

    Regist(EWorldMsg::LoginSuccess,     &BasicProcessor::OnLoginSuccess);
    Regist(EWorldMsg::KeepAliveCandidate, &BasicProcessor::OnKeepAliveCandidate);
    Regist(EWorldMsg::KeepAliveExpired, &BasicProcessor::OnKeepAliveExpired);

    RegisterPackets();
}

// 이 세션의 주인을 정한다. **로그인을 통과했으면 playerId, 아니면 세션 id**(불변 규칙 3).
//
// 로그인 전에는 playerId 가 없으므로 세션 id 말고는 쓸 것이 없고, 통과한 뒤에는 그 사람의
// 일이 -- 존에서 올라온 것이든 게이트웨이에서 온 것이든 -- 같은 레인에 모여야 한다.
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
// **owner = 게이트웨이 세션 id.** 게이트웨이가 1대면 이 단계는 BASIC 스레드 하나만 쓴다.
// 그래도 여기서 하는 이유는 소켓 스레드를 PlayerManager 락 뒤에 세우지 않기 위해서다
// (클래스 주석의 측정 결과).
void BasicProcessor::OnRecvStream(const Core::OwnerId& /*owner*/, const std::shared_ptr<const RecvStreamBody>& body)
{
    // 게이트웨이에서 오는 것은 전부 G2WRelay 봉투다(클라이언트 패킷도, 접속 알림도).
    const auto relay = body->packetId == PacketId::G2WRelay ? Common::UnwrapRelay(body->payload)
                                                           : std::optional<Common::RelayView>{};
    if (!relay)
    {
        LOG.Warning(ELogCategory::Gateway, "봉투를 읽을 수 없는 패킷, 버림")
            .KV("PacketId", static_cast<uint16_t>(body->packetId))
            .KV("PayloadSize", body->payload.size());
        return;
    }
    const auto clientSessionId = static_cast<Core::SessionId>(relay->envelope.clientSessionId);
    const auto innerPacketId = static_cast<PacketId>(relay->envelope.innerPacketId);

    // 이 Gateway 의 접속 목록을 이 레인에서 고친다(OnGatewayLinkClosed 가 쓴다).
    if (innerPacketId == PacketId::G2WClientConnected || innerPacketId == PacketId::G2WClientDisconnected)
    {
        const std::lock_guard lock(_gatewayClientsMutex);
        auto& clients = _gatewayClients[body->session ? body->session->Id() : Core::SessionId{}];
        if (innerPacketId == PacketId::G2WClientConnected)
        {
            clients.insert(clientSessionId);
        }
        else
        {
            clients.erase(clientSessionId);
        }
    }

    // **자기 자신에게 다시 넣는다.** 프로세서를 바꾸는 게 아니라 주인을 바꿔 스레드를 옮기는
    // 것이 목적이다 -- 여기서 비로소 접속자 수만큼 갈라진다. 본문은 복사하지 않고 같은 객체를 넘긴다.
    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::FromClientStream, GetProcessorId(), OwnerOf(clientSessionId), body);
}

// 존 링크도 같은 2단이다. **owner = 존 세션 id.**
void BasicProcessor::OnRecvZoneStream(const Core::OwnerId& /*owner*/, const std::shared_ptr<const RecvStreamBody>& body)
{
    // **존 등록은 이 링크 레인에서 바로 처리한다.** 링크 해제(OnZoneLinkClosed)가 같은 주인(링크
    // 세션 id)으로 이 레인에 오므로, 등록이 해제보다 늦게 돌아 끊긴 링크가 등록부에 되살아나는
    // 일이 없다. 등록은 사람이 주인이 아니라 다른 레인으로 옮길 이유도 없다.
    if (body->packetId == PacketId::Z2WZoneRegister || body->packetId == PacketId::Z2WGhostSync)
    {
        DispatchFromZone(body->packetId, body->session, body->payload);
        return;
    }

    // 나머지는 전부 봉투다. 주인은 봉투 맨 앞에 있다: 클라이언트로 내려보낼 것(Z2WRelay)은 세션 id 라
    // 캐시로 playerId 를 찾고, 사람 단위 봉투(Z2WPlayerStream)는 playerId 가 바로 실려 있다.
    std::optional<Core::OwnerId> owner;
    if (body->packetId == PacketId::Z2WRelay)
    {
        if (const auto clientSessionId = Core::PeekOwnerId<Core::SessionId>(body->payload))
        {
            owner = OwnerOf(*clientSessionId);
        }
    }
    else if (body->packetId == PacketId::Z2WPlayerStream)
    {
        if (const auto playerId = Core::PeekOwnerId<int64_t>(body->payload))
        {
            owner = Core::OwnerId{static_cast<int64_t>(*playerId)};
        }
    }

    if (!owner)
    {
        LOG.Warning(ELogCategory::Zone, "봉투를 읽을 수 없는 패킷, 버림")
            .KV("PacketId", static_cast<uint16_t>(body->packetId))
            .KV("PayloadSize", body->payload.size());
        return;
    }

    Core::PushMsg<Core::EProducerType::Basic>(
        EWorldMsg::FromZoneStream, GetProcessorId(), *owner, body);
}


// ── ③ 콘텐츠 ────────────────────────────────────────────────────────────────
// **owner = playerId(로그인 전이면 clientSessionId).**
void BasicProcessor::OnRecvFromClientStream(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    DispatchFromGateway(body.packetId, body.session, body.payload);
}

// **owner = 패킷마다 다르다**(playerId 또는 zoneId).
void BasicProcessor::OnFromZoneStream(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    DispatchFromZone(body.packetId, body.session, body.payload);
}

void BasicProcessor::OnZoneLinkClosed(const Core::OwnerId& owner)
{
    RemoveZoneLink(static_cast<Core::SessionId>(owner.value));
}

void BasicProcessor::OnGatewayLinkClosed(const Core::OwnerId& owner)
{
    // **Gateway 가 접속 종료를 하나씩 보내 줄 수 없게 됐으니 여기서 만든다.** 대상은 이 링크 레인이
    // 기록해 둔 접속 목록이다(PlayerManager 가 아니다). 이 레인이 접속 통지를 각자의 레인에 넣은 뒤라,
    // 같은 주인으로 넣는 종료는 그 접속 처리 뒤에 돈다 -- 아직 등록 전인 접속도 빠지지 않는다.
    // 이후는 평소의 접속 종료 경로(두 단계 퇴장 포함)를 그대로 탄다.
    const auto gatewaySessionId = static_cast<Core::SessionId>(owner.value);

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
        // Gateway 가 보냈을 것과 같은 봉투를 만든다.
        RecvStreamBody body{};
        body.packetId = PacketId::G2WRelay;
        body.payload = Common::WrapRelay(clientSessionId, static_cast<uint16_t>(PacketId::G2WClientDisconnected),
                                         Common::ToBytes(Common::G2WClientDisconnected{}));

        Core::PushMsg<Core::EProducerType::Basic>(
            EWorldMsg::FromClientStream, GetProcessorId(), OwnerOf(clientSessionId), std::move(body));
    }

    LOG.Warning(ELogCategory::Gateway, "Gateway 연결 종료, 소속 접속자를 정리한다")
        .KV("GatewaySessionId", gatewaySessionId).KV("Players", clients.size());
}


void BasicProcessor::RegisterPackets()
{
    _gatewayDispatcher.Register(this, &BasicProcessor::HandleFromClient);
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

void BasicProcessor::DispatchFromGateway(const PacketId packetId, const Core::Session::SPtr& gatewaySession,
                                        const std::span<const byte> payload)
{
    _gatewayDispatcher.Dispatch(packetId, gatewaySession, payload);
}

void BasicProcessor::DispatchFromZone(const PacketId packetId, const Core::Session::SPtr& zoneSession,
                                     const std::span<const byte> payload)
{
    _zoneDispatcher.Dispatch(packetId, zoneSession, payload);
}

void BasicProcessor::RemoveZoneLink(const Core::SessionId zoneSessionId)
{
    // 이 연결이 등록해둔 zoneId가 여러 개일 수 있다(한 Zone 서버 프로세스가 존 여러 개를
    // 호스팅) -- 전부 지워야 끊긴 세션으로 계속 라우팅되는 걸 막을 수 있다.
    _zoneRegistry.WLock()->RemoveBySession(zoneSessionId);
    LOG.Info(ELogCategory::Zone, "Zone 연결 종료").KV("SessionId", zoneSessionId);

    // **퇴장 완료를 기다리던 사람 중 그 존이 사라진 사람은 퇴장 완료를 대신 만들어 준다.** 응답을
    // 보낼 존이 없으니 기다리면 캐시가 영영 남는다. 다만 **여기서 바로 지우지 않고** 그 사람의
    // 레인(playerId)에 넣는다 -- 이 링크로 먼저 받아 그 레인에 줄 서 있는 UnitOfWork 가 있으면 그것이
    // 먼저 반영돼야 한다. 이 링크 레인이 그것들을 먼저 넣었으므로 레인 안의 순서가 그대로 지켜진다.
    // Snapshot 을 먼저 지역 변수로 받는다 -- 범위 for 의 초기식에 두면 읽기 잠금이 반복 내내 살 수 있다.
    const auto players = _playerManager->Snapshot();
    for (const auto& player : players)
    {
        if (!player->IsLeaving() || _zoneRegistry->Find(player->GetZoneKey()))
        {
            continue;
        }

        // 존이 보냈을 것과 같은 봉투를 만든다.
        const auto playerId = player->GetPlayerId();
        RecvStreamBody body{};
        body.packetId = PacketId::Z2WPlayerStream;
        body.payload = Common::WrapPlayerStream(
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

    // **등록만 한다. 존 입장은 여기가 아니라 로그인 성공 시점이다**(CompleteLogin).
    // TCP 연결만으로 게임을 시작하던 예전 동작을 바꾼 지점이고, 그래서 이 시점의
    // PlayerInfo는 authenticated=false / zoneId=0이다. 무패킷 시간 초과는 로그인 전에도 이 접속 시각부터 센다(KeepAlivePolicy) --
    // Gateway 는 첫 패킷 하나만 보므로, 첫 패킷 뒤 로그인하지 않고 조용한 연결은 World 가 끊는다.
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

    // **두 단계 퇴장.** 여기서는 존에 퇴장만 지시하고 캐시는 남긴다. 종료는 Gateway 링크로,
    // 그 직전 요청의 UnitOfWork 는 Zone 링크로 와서 둘의 도착 순서가 보장되지 않는다 -- 여기서
    // 지우면 늦게 온 UnitOfWork 가 "없는 사람"으로 버려져 DB 에 남지 않는다. 존은 그 사람의
    // 변경을 다 보낸 뒤 퇴장 완료를 보내고, 그걸 받은 HandleLeaveZoneDone 이 지운다.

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

    // 클라이언트 원본(C2Z)이면 존이 처리하지 못하고 되돌린 요청이다. 나머지는 존이 World 에 보낸 것(Z2W).
    if (Common::DirectionOf(innerPacketId) == Common::EPacketDirection::C2Z)
    {
        BounceToCurrentZone(context, innerPacketId, packet.innerPayload);
        return;
    }

    _zoneStreamDispatcher.Dispatch(innerPacketId, context, packet.innerPayload);
}

void BasicProcessor::BounceToCurrentZone(const ZoneStreamContext& context, const PacketId innerPacketId,
                                         const std::span<const byte> innerPayload)
{
    // **이 메시지는 그 사람의 레인(playerId)에서, 같은 링크로 먼저 온 이동 요청 뒤에 돈다.** 그래서
    // 여기서 보는 zoneId 는 이동이 끝난 뒤의 존(또는 되돌려진 원래 존)이다.
    const auto playerId = context.playerId;
    const auto player = _playerManager->Get(playerId);
    if (!player || player->IsLeaving() || player->clientSessionId != context.clientSessionId)
    {
        // 접속이 끊겼다. 요청한 사람이 없으므로 버린다.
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
                             innerPacketId, innerPayload);
}

void BasicProcessor::HandleLeaveZoneDone(const ZoneStreamContext& context, const Common::Z2WLeaveZoneDone& packet)
{
    const auto clientSessionId = context.clientSessionId;
    const auto player = _playerManager->Get(clientSessionId);

    // 핸드오프로 떠난 존도 퇴장 완료를 보낸다 -- 그건 접속 종료와 상관없으므로 무시한다.
    // 퇴장 중이고, 응답한 존이 지금 그 사람이 있는 존·채널일 때만 끝난 것이다. 그 존이 이미 끊겼으면
    // (RemoveZoneLink 가 대신 만든 응답) 연결을 비교할 수 없으니 zoneId 만 본다.
    if (!player || !player->IsLeaving() || player->GetPlayerId() != context.playerId ||
        player->GetZoneId() != packet.zoneId)
    {
        return;
    }
    if (_zoneRegistry->Find(player->GetZoneKey()) && !IsFromCurrentZone(*player, context.zoneSession))
    {
        return;
    }

    ReleaseZone(*player);
    _playerManager.WLock()->Remove(clientSessionId);
    LOG.Info(ELogCategory::Gateway, "퇴장 완료, 캐시를 지움")
        .KV("ClientSessionId", clientSessionId).KV("PlayerId", context.playerId);
}

void BasicProcessor::HandleFromClient(const Core::Session::SPtr& gatewaySession,
                                     const Common::G2WRelay& packet)
{
    const auto innerPacketId = static_cast<PacketId>(packet.envelope.innerPacketId);

    // 접속 알림(G2W)은 Gateway 가 직접 실은 것이다. 클라이언트는 이 대역을 실을 수 없다(Gateway 가 거른다).
    if (Common::DirectionOf(innerPacketId) == Common::EPacketDirection::G2W)
    {
        _gatewayStreamDispatcher.Dispatch(
            innerPacketId,
            GatewayStreamContext{
                .gatewaySession = gatewaySession,
                .clientSessionId = static_cast<Core::SessionId>(packet.envelope.clientSessionId),
            },
            packet.innerPayload);
        return;
    }

    // Gateway 가 이미 걸렀지만 여기서도 본다 -- 다른 Gateway 구현이나 직접 접속 테스트처럼
    // 그 홉을 안 거친 경로가 있고, 봉투 안쪽은 이 시점에 처음 열린다.
    if (!Common::IsClientPacket(packet.envelope.innerPacketId))
    {
        LOG.Warning(ELogCategory::Gateway, "봉투 안이 클라이언트가 보내는 대역이 아니다, 버림")
            .KV("ClientSessionId", packet.envelope.clientSessionId)
            .KV("InnerPacketId", packet.envelope.innerPacketId);
        return;
    }

    // **표를 찾을 때만 잠긴다.** 꺼낸 뒤의 읽기는 이 사람의 레인이라 락이 없다 -- 예전에는
    // 여기서 우편 맵과 재화 맵까지 통째로 복사해 왔다(프레임마다).
    const auto client = _playerManager->Get(packet.envelope.clientSessionId);

    // **무패킷 시간 초과의 시각을 여기서 갱신한다.** 클라이언트 패킷은 무엇이든(C2WPing·로그인·존으로 갈 C2Z) 이 자리를 지나므로
    // 존 안에서 움직이는 사람은 ping 이 없어도 끊기지 않는다. 판정은 TIMER 레인이 이 값을 읽어 한다(KeepAlivePolicy).
    if (client)
    {
        client->TouchReceive(_keepAlive.Now());
    }

    // ping 은 시각 갱신이 전부다. 응답하지 않는다(왕복 시간은 존 안의 C2ZEcho 가 잰다).
    if (innerPacketId == PacketId::C2WPing)
    {
        return;
    }

    // **C2W 대역만 World가 끝점이다.** 봉투를 벗겨 직접 처리하고 존으로 넘기지 않는다.
    // 대역으로 가르므로 로그인 말고 다른 C2W 패킷이 생겨도 이 분기는 그대로다.
    if (Common::DirectionOf(innerPacketId) == Common::EPacketDirection::C2W)
    {
        // **같은 레인에서 그대로 이어진다** -- 프로세서만 갈아탈 뿐이라 메시지로 돌릴
        // 이유가 없다(돌리면 홉과 페이로드 복사가 하나씩 는다).
        _loginProcessor.HandleClientPacket(gatewaySession, packet.envelope.clientSessionId, innerPacketId,
                                           packet.innerPayload);
        return;
    }

    // 여기부터는 clientSessionId만 보고 나머지는 손대지 않은 채 Zone에 재전송한다.
    // World는 게임 패킷의 내용을 해석할 필요가 없다.
    if (!client)
    {
        return;
    }

    // 로그인을 통과하지 않은 연결의 게임 패킷은 존까지 가지 않는다. 존은 입장한 사람만
    // 알고 있어서 어차피 버려지지만, 인증 판정을 World 한 곳에 두는 편이 추적이 쉽다.
    if (!client->IsAuthenticated())
    {
        LOG.Warning(ELogCategory::Gateway, "로그인 전 게임 패킷, 버림")
            .KV("ClientSessionId", packet.envelope.clientSessionId)
            .KV("InnerPacketId", packet.envelope.innerPacketId);
        return;
    }

    const auto zoneLink = _zoneRegistry->Find(client->GetZoneKey());
    if (!zoneLink)
    {
        return;
    }

    // **봉투를 다시 씌운다** -- 안쪽 내용은 여전히 해석하지 않지만, 존의 BASIC 레인은
    // 주인이 playerId 라 그 값이 봉투에 실려 있어야 한다. World 는 이미 알고 있다.
    Common::SendPlayerStream(zoneLink->zoneSession, PacketId::W2ZPlayerStream, client->GetPlayerId(),
                             packet.envelope.clientSessionId, innerPacketId, packet.innerPayload);
}

void BasicProcessor::HandleZoneRegister(const Core::Session::SPtr& zoneSession,
                                       const Common::Z2WZoneRegister& registerPacket)
{
    if (registerPacket.channel.Value() == 0)
    {
        LOG.Error(ELogCategory::Zone, "채널 0으로 등록하려는 존, 거절").KV("ZoneId", registerPacket.zoneId);
        return;
    }

    _zoneRegistry.WLock()->Add(ZoneKey{registerPacket.zoneId, registerPacket.channel}, zoneSession,
                               registerPacket.xMin, registerPacket.xMax,
                               registerPacket.yMin, registerPacket.yMax);

    LOG.Info(ELogCategory::Zone, "Zone 등록")
        .KV("ZoneId", registerPacket.zoneId).KV("Channel", registerPacket.channel)
        .KV("XMin", registerPacket.xMin).KV("XMax", registerPacket.xMax)
        .KV("YMin", registerPacket.yMin).KV("YMax", registerPacket.yMax);
}

void BasicProcessor::HandleForwardToWorld(const Core::Session::SPtr& /*zoneSession*/,
                                         const Common::Z2WRelay& packet)
{
    // 헤더의 clientSessionId만 들여다보고 나머지는 **봉투째** 그대로 Gateway로 재전송한다.
    const auto client = _playerManager->Get(packet.envelope.clientSessionId);
    if (!client || !client->gatewaySession)
    {
        return;
    }

    client->gatewaySession->SendPacket(PacketId::W2GRelay, packet.raw);
    WorldPerf::Instance().AddRelay(packet.raw.size());
}

void BasicProcessor::HandleGhostSync(const Core::Session::SPtr& zoneSession, const Common::Z2WGhostSync& sync)
{
    // **보낸 연결이 그 존·채널의 주인일 때만 넘긴다.** 다른 존이 남의 번호로 보낸 조각은 받는 쪽에서 가를 수 없다.
    // 주인이 아니면 빈 목록이다. 보내기는 표 잠금을 놓은 뒤에 한다(대상 목록은 세션을 복사해 들고 있다).
    const ZoneKey source{sync.zoneId, sync.channel};
    const auto targets = _zoneRegistry->FindGhostTargetsFrom(source, zoneSession);

    // 받을 존마다 그 존 근처 것과 그 존이 대상인 경계 타격만 골라 다시 싼다. 고를 것이 없어도 보낸다(FilterGhostSyncFor 주석).
    // 경로 A 의 비용이 여기다 -- 모든 고스트가 World 에서 풀렸다 다시 묶인다.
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
    // **지금 그 존에 있는 그 사람의 요청만 받는다.** 접속이 끊긴 뒤 늦게 도착한 요청을
    // 그대로 처리하면, 퇴장 통지는 이미 원래 존으로 나갔으므로 대상 존에 빈 모델의 Player가
    // 만들어져 영영 남는다(같은 사람이 재로그인해 그 존에 들어가면 그 유령을 그대로 쓴다).
    // 이미 처리한 이동의 늦은 사본도 같은 검사로 걸러진다 -- 그때는 zoneId 가 이미 바뀌어 있다.
    // 접속이 끊겨 퇴장 완료를 기다리는 사람도 옮기지 않는다 -- 퇴장 지시는 지금 존으로 나갔다.
    const auto player = _playerManager->Get(context.clientSessionId);
    if (!player || player->IsLeaving() || player->GetPlayerId() != context.playerId ||
        player->GetZoneId() != transfer.zoneId || !IsFromCurrentZone(*player, context.zoneSession))
    {
        LOG.Warning(ELogCategory::Zone, "현재 위치와 맞지 않는 존 이동 요청, 버림")
            .KV("ClientSessionId", context.clientSessionId).KV("PlayerId", context.playerId)
            .KV("FromZoneId", transfer.zoneId);
        return;
    }

    const auto sourceKey = player->GetZoneKey();
    const auto targetZoneId = _zoneRegistry->FindZoneContaining(transfer.x, transfer.y);
    if (!targetZoneId)
    {
        // 어느 존도 담당하지 않는 좌표다(존 격자에 구멍이 있거나, 그 행을 담당하는 Zone
        // 프로세스가 안 떠 있는 경우). 보낸 존은 그 사람을 존 이동 잠금을 건 채 들고 있으므로,
        // 여기서 그냥 return하면 잠금이 풀리지 않아 **경계에 영영 갇힌다**.
        // 그래서 이동을 취소하고 원래 존 안쪽으로 되돌려 넣는다.
        ReturnToSourceZone(*player, transfer);
        return;
    }

    // **채널은 지금 번호를 먼저 본다.** 같이 다니던 사람들이 존을 넘을 때마다 흩어지지 않게 하고, 그 채널이
    // 정원을 넘었을 때만 대상 존의 가장 한산한 채널로 보낸다.
    const auto targetChannel = _zoneRegistry->PickChannel(*targetZoneId, sourceKey.channel, _channelCapacity);
    const ZoneKey targetKey{*targetZoneId, targetChannel.value_or(Common::ChannelId{})};
    const auto targetZoneLink = targetChannel ? _zoneRegistry->Find(targetKey) : std::optional<ZoneInfo>{};
    if (!targetZoneLink)
    {
        // 그 사이 대상 존 링크가 끊겼다. 그냥 돌아가면 보낸 존의 이동 잠금이 풀리지 않는다.
        ReturnToSourceZone(*player, transfer);
        return;
    }

    // **떠난 존에 퇴장을 알린다.** 대상 존은 그 사람의 Player 를 World 캐시로 새로 만들고,
    // 떠난 존은 이 통지를 받아 자기 것을 지운다. 이게 없으면 떠난 존에 Player 와 우편함이
    // 유령으로 남아, 만료 스윕이 같은 우편을 한 번 더 지우고 클라이언트도 삭제 통지를 두 번
    // 받는다. 접속이 끝날 때까지 안 지워지므로 메모리도 샌다.
    //
    // Zone 프로세스는 존마다 World 링크를 따로 열어서(ZoneApp) 존이 다르면 링크도 늘 다르다.
    // 그래서 가로(같은 프로세스)와 세로(다른 프로세스) 이동이 같은 경로를 탄다 -- 같은
    // 프로세스라고 Player 를 그대로 옮기는 지름길은 없다.
    const auto sourceZoneLink = _zoneRegistry->Find(sourceKey);
    if (sourceZoneLink && sourceZoneLink->zoneSession != targetZoneLink->zoneSession)
    {
        Common::SendPlayerStream(sourceZoneLink->zoneSession, PacketId::W2ZPlayerStream, context.playerId,
                                 context.clientSessionId,
                                 Common::W2ZLeaveZone{.reason = Common::ELeaveReason::Handoff});
    }

    // **표를 고치는 게 아니라 그 사람을 고친다** -- 표 자체는 그대로라 쓰기 락이 필요 없다.
    // 이 메시지의 주인이 그 playerId 라 같은 사람의 다른 일과 겹치지 않는다.
    MoveToZone(*player, targetKey);

    // 여기서 zoneId의 뜻이 "보낸 존"에서 "목표 존"으로 바뀐다 -- 타입도 같이 바뀐다.
    const Common::W2ZEnterZoneHead enterZone = Common::ToEnterZoneHead(transfer, *targetZoneId);

    // **캐시의 콘텐츠를 다시 실어 보낸다.** 이게 없으면 전입한 존이 빈 우편함·빈 지갑으로
    // 시작해서, 존 경계를 넘을 때마다 그 사람의 우편이 사라진다.
    //
    // 존이 이동을 요청하기 **전에** 보낸 변경 스트림은 같은 TCP 링크라 도착 순서가 유지되고,
    // 같은 주인이라 같은 레인에서 순서대로 처리되므로 여기서 읽는 캐시에 이미 들어 있다.
    //
    // 이동을 요청한 **뒤에는** 떠난 존이 그 사람의 변경을 만들지 않는다(존 이동 잠금이 선 채로
    // 콘텐츠 잠금이 변경을 막는다 -- Unit::LockContentShared). 그래서 이 스냅샷이 마지막 상태다.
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
    // **자기 자신에게 다시 넣는다**(OnRecvStream 과 같은 2단). 이 레인(Gateway 세션 id)에 먼저 줄 선 그 사람의 패킷은 이미 그 사람 레인으로
    // 넘어갔으므로, 거기서도 이 후보가 그 뒤에 선다. 주인은 TIMER 가 고를 때 정한 값이다 -- 그 사이 로그인이 끝나 패킷 주인이 playerId 로
    // 바뀌었으면 이 후보는 clientSessionId 레인에 가지만, 받는 쪽이 "그 사이 인증됨"으로 거른다(다음 검사가 playerId 레인으로 넣는다).
    Core::PushMsg<Core::EProducerType::Basic>(EWorldMsg::KeepAliveExpired, GetProcessorId(), body.owner, body);
}

void BasicProcessor::OnKeepAliveExpired(const Core::OwnerId& owner, const KeepAliveExpiredBody& body)
{
    // **판정을 이 레인에서 다시 한다.** TIMER 가 고른 뒤 이 메시지가 돌기 전에 패킷이 왔거나(시각 갱신), 접속이 끊겼거나(떠나는 중),
    // 같은 계정이 다른 접속으로 들어왔을 수 있다 -- 셋 다 이 사람의 다른 일과 같은 레인이라 여기서 본 값이 맞다.
    //
    // **고를 때의 접속(clientSessionId)으로 찾는다**(2차 리뷰 C1-01). playerId 색인으로 찾으면 같은 계정이 다른 접속으로 다시 들어온 뒤에는
    // 새 접속이 나와 "세션 불일치"로 돌아가므로, 남은 옛 접속은 끊기지 않고 TIMER 가 매 검사 다시 골랐다. 옛 접속과 새 접속은 playerId 가
    // 같아 같은 레인이고, 끊기 표시(TryMarkDisconnectRequested)는 찾은 그 접속에만 선다.
    //
    // 로그인 전 후보(beforeLogin)는 clientSessionId 레인에 있다. 여기서 볼 수 있는 것은 그 레인 전용 값뿐이라:
    //   - 그 사이 인증됐으면(로그인 성공) 그 사람은 이제 playerId 레인 몫이다 -- 손대지 않는다(다음 검사가 playerId 레인으로 넣는다).
    //   - 로그인 DB 왕복 중(loginInProgress)이면 끊지 않는다. 결말(실패 응답·인증 확정)에서 시각을 다시 세므로 그 뒤부터 센다.
    // loginInProgress 가 꺼져 있으면 DB 왕복이 없으니 다른 레인이 인증을 세울 수 없다(세우는 곳이 그 왕복의 끝이다).
    // 로그인 뒤 후보는 playerId 레인에 있다. 찾은 접속의 playerId 가 이 레인의 주인과 같을 때만 본다(그 사람 레인 전용 값을 읽는 자리라서).
    const auto now = _keepAlive.Now();
    const auto player = _playerManager->Get(body.clientSessionId);
    if (!player || player->IsDisconnectRequested() || !player->gatewaySession || !_keepAlive.IsExpired(*player, now))
    {
        return;
    }
    if (body.beforeLogin ? (player->IsAuthenticated() || player->loginInProgress)
                         : player->GetPlayerId().Value() != owner.value)
    {
        return;
    }

    // **Gateway 는 소켓만 닫는다.** 정리(캐시·존 퇴장)는 여기서 하지 않는다 -- 닫힌 뒤 Gateway 가 보내는 G2WClientDisconnected 가
    // 평소 끊김과 같은 길(두 단계 퇴장)을 탄다. Gateway 링크가 이미 끊겼으면 보내기는 버려지고, 링크 해제 쪽이 같은 정리를 한다.
    // 끊기 표시는 같은 계정의 새 로그인(로그인 DB 레인)도 세우므로 세우기 한 번의 결과로 정한다 -- 진 쪽은 보내지 않는다(5차 리뷰 C1-02).
    if (!player->TryMarkDisconnectRequested())
    {
        return;
    }
    Common::SendPacket(player->gatewaySession,
                       Common::W2GDisconnectClient{.clientSessionId = static_cast<uint64_t>(body.clientSessionId)});

    LOG.Warning(ELogCategory::Gateway, "클라이언트 무패킷 시간 초과, Gateway 에 끊기를 지시한다")
        .KV("ClientSessionId", body.clientSessionId).KV("PlayerId", player->GetPlayerId())
        .KV("BeforeLogin", body.beforeLogin)
        .KV("SilentMs", std::chrono::duration_cast<std::chrono::milliseconds>(now - player->GetLastReceive()).count())
        .KV("TimeoutMs", _keepAlive.Settings().timeout.count());
}

void BasicProcessor::CompleteLogin(const Common::PlayerId playerId)
{
    // **이 조회가 곧 "적재와 인증이 끝났는가"의 확인이다** -- playerId 로 색인된 사람은
    // CompleteAuth 를 통과한 사람뿐이라(PlayerManager::CompleteAuth), 따로 플래그를 볼 필요가
    // 없다. 못 찾으면 그 사이에 접속이 끊긴 것이다.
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

    // **인증이 이미 서 있다.** 그래서 존이 없어도 "로그인 실패"가 아니라 "로그인은 됐고
    // 들어갈 존이 없다"이고, playerId 와 이름을 실어 그대로 알린다
    // (EErrorCode::LoginNoZoneAvailable 의 뜻이 그것이다).
    //
    // **채널은 1번부터 채운다.** 정원 안이면 1채널에 모아 서로 보이게 하고, 넘치면 가장 한산한 채널로 나눈다.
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

    // 어디로 어느 좌표에 들어갈지는 여기가 정하고, 그 사람에게 속한 것은 그 사람이 싣는다.

    // 결과를 먼저 보낸다 -- 클라이언트가 로딩 화면으로 넘어간 뒤에 존 입장 통지를 받는
    // 순서가 되어야 "로그인은 됐는데 화면이 안 넘어간다"가 안 생긴다.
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
    Common::W2ZEnterZone packet{.head = enterZone};

    // **자기 것은 자기가 싣는다.** 어디로 어느 좌표에 들어갈지는 위에서 head에 적었고,
    // 우편·재화처럼 그 사람에게 속한 것만 여기서 채워진다. 캐시가 없는 사람은 부르는 쪽이
    // 이미 걸렀다 -- 빈 몸으로 보내면 대상 존에 빈 모델의 Player 가 생긴다.
    player.OutEnterZone(packet);
    FitMailsInFrame(packet, player.clientSessionId);

    Common::SendPlayerStream(zoneSession, PacketId::W2ZPlayerStream, player.GetPlayerId(), player.clientSessionId,
                             packet);
}

void BasicProcessor::ReturnToSourceZone(PlayerInfo& player, Common::Z2WZoneTransfer transfer)
{
    // transfer.zoneId는 핸드오프를 요청한(= 보낸) 존이다. 되돌리는 것이라 목표도 같다.
    const auto sourceZoneLink = _zoneRegistry->Find(player.GetZoneKey());
    if (!sourceZoneLink)
    {
        // 보낸 존까지 끊긴 상황이라 되돌릴 곳이 없다. 클라이언트는 연결은 유지되지만 어느
        // 존에도 없는 상태가 되므로, 원인을 남겨 둔다.
        LOG.Warning(ELogCategory::Zone, "이동 대상 존도 원래 존도 없어 플레이어를 되돌릴 수 없음")
            .KV("ClientSessionId", player.clientSessionId)
            .KV("FromZoneId", transfer.zoneId).KV("X", transfer.x).KV("Y", transfer.y);
        return;
    }

    // 원래 존 사각형 안쪽으로 최소한만 밀어 넣는다. xMax/yMax는 배타적 경계라 그대로 쓰면
    // 다시 "구간 밖"으로 판정되므로 살짝 안쪽을 쓴다.
    constexpr float Epsilon = 0.001f;
    transfer.x = std::clamp(transfer.x, sourceZoneLink->xMin, sourceZoneLink->xMax - Epsilon);
    transfer.y = std::clamp(transfer.y, sourceZoneLink->yMin, sourceZoneLink->yMax - Epsilon);

    const Common::W2ZEnterZoneHead enterZone = Common::ToEnterZoneHead(transfer, transfer.zoneId);

    SendEnterZone(sourceZoneLink->zoneSession, player, enterZone);

    LOG.Warning(ELogCategory::Zone, "이동 대상 존이 없어 원래 존으로 되돌림(월드 경계 밖)")
        .KV("ClientSessionId", player.clientSessionId).KV("ZoneId", enterZone.zoneId)
        .KV("X", enterZone.x).KV("Y", enterZone.y);
}

void BasicProcessor::HandleUnitOfWorkStream(const ZoneStreamContext& context,
                                           const Common::Z2WUnitOfWorkStream& packet)
{
    // **여기는 BASIC 레인이고 주인은 playerId다.** 그래서 그 사람의 접속 종료
    // (HandleClientDisconnected)와 같은 레인에서 차례로 처리되어, 지워진 사람의 캐시를
    // 되살리지 않는다. 예전에는 이 스트림만 BASIC을 건너뛰고 DB 그룹으로 직행해서,
    // **World 캐시가 로그인 시점 스냅샷에 멈춰 있었다** -- 존에서 만든 우편이 핸드오프에서
    // 사라지던 원인이 그것이다.
    //
    // 같은 레인이 지키는 것은 **들어온 뒤의 순서**뿐이다. 접속 종료는 Gateway 링크로, 이
    // 스트림은 Zone 링크로 오므로 두 링크 사이의 도착 순서는 보장되지 않는다. 그래서 종료는
    // 캐시를 바로 지우지 않고 존의 퇴장 완료를 기다린다(두 단계 퇴장, HandleClientDisconnected).
    //
    // **스트림 해석은 이미 끝났다**(디스패치 앞에서). 잘린 스트림은 여기까지 오지 않으므로
    // 아래 트랜잭션 안에서 중간에 빠져나갈 길이 없다 -- 그게 이 패킷에 구조체를 둔 이유다.
    // **스트림의 주인은 봉투의 playerId 다**(불변 규칙 3) -- 존과 World 가 같은 값을 쓴다.
    const auto playerId = context.playerId;

    // **캐시에 없는 playerId 는 버린다.** 표에는 로그인이 확정한 사람만 있으므로, 이
    // 조회가 곧 "존이 실어 보낸 주인이 진짜인가"의 검증이다 -- DB 키를 존이 부르는 대로
    // 쓰지 않는 신뢰 경계가 여기다.
    //
    // **표를 찾을 때만 잠긴다.** 반영 자체는 락 없이 돈다 -- 이 메시지의 주인이 playerId 라
    // 그 사람의 스트림은 한 레인에서 순서대로 처리되기 때문이다.
    const auto player = _playerManager->Get(playerId);
    if (!player)
    {
        // 접속이 이미 끊겨 캐시가 사라진 뒤다. 되돌릴 방법이 없으므로 사실만 남긴다.
        LOG.Error(ELogCategory::Db, "UnitOfWork 스트림의 플레이어를 찾을 수 없어 버린다")
            .KV("PlayerId", playerId).KV("RequestId", packet.requestId)
            .KV("TaskCount", packet.tasks.size());
        return;
    }


    // **반영하기 전에 전부 검사한다.** 태스크의 Prev 는 World 가 이미 들고 있어야 하는
    // 값이라, 어긋났다면 두 쪽 상태가 벌써 갈린 것이다. 하나라도 어긋나면 **스트림 전체를
    // 버린다** -- 일부만 반영하면 존에도 World 에도 없던 상태가 새로 생긴다.
    //
    // 버린 뒤에 캐시와 DB 는 옛 값에 머문다(그 대가는 다음 핸드오프에 실려 간다). 그래서
    // VerifyUnitOfWork 가 남기는 로그가 원인을 쫓는 유일한 단서다.
    if (!player->VerifyUnitOfWork(packet))
    {
        return;
    }

    // **UnitOfWork 하나 = 커맨드 목록 하나 = 트랜잭션 하나.** 우편 지급과 골드 차감처럼
    // 모델 두 개에 걸친 변경이 반쪽만 남지 않게 하려는 것이다. **검사를 통과한 뒤에 연다** --
    // 버릴 스트림 때문에 빈 트랜잭션이 DB 레인으로 나가지 않게.
    //
    // 주인이 clientSessionId가 아니라 playerId인 이유: DB 작업은 세션이 아니라 그 플레이어에
    // 묶이는 일이라, 재접속해서 세션이 바뀌어도 같은 DB 레인을 유지해야 한 사람의 쓰기가
    // 도착 순서대로 직렬화된다(LoginProcessor::LoadPlayerContent 주석과 짝).
    std::vector<Core::DbCommand> commands;

    // **그 사람이 자기 것을 반영한다** -- 메모리를 고치고 같은 변경을 SP로 적는다.
    player->ApplyUnitOfWork(packet, commands);

    // 쌓인 SP를 DB 레인으로 한 번에 넘긴다. 결과를 기다리지 않는다(메모리가 권위, DbProcessor 주석).
    DbProcessor::Execute(static_cast<uint64_t>(playerId.Value()), std::move(commands), true, {});
}

