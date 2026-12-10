#include "pch.h"
#include "Processor/ZoneProcessor.h"

#include "Player/LevelModel.h"
#include "Player/Player.h"
#include "Player/PlayerContents.h"
#include "Player/PlayerLevel.h"
#include "Player/PlayerLoot.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Data/GameData.h"

namespace
{
    // 표에 없는 직업이면(옛 World, 표에서 지운 직업) 막지 않고 기본 직업으로 들이고 크게 남긴다: 막으면 그 계정은 들어올 길이 없다.
    // 기본 직업 줄은 ClassTable::OnLoaded 가 기동 때 있음을 보장한다.
    [[nodiscard]] const ClassSpec& ClassSpecFor(const Common::PlayerId playerId, const Common::ECharacterClass characterClass)
    {
        const auto& data = GetGameData();
        if (const auto* const spec = data.Get<ClassSpec>(characterClass); spec != nullptr)
        {
            return *spec;
        }
        LOG.Error(ELogCategory::Zone, "입장 패킷의 직업이 classes.csv 에 없다 -- 기본 직업으로 들인다")
            .KV("PlayerId", playerId).KV("ClassId", std::to_underlying(characterClass));
        return *data.Get<ClassSpec>(Common::kDefaultClass);
    }
}

ZoneProcessor::ZoneProcessor(Zone::SPtr zone)
    : _zone(std::move(zone))
{
    _worldDispatcher.Register(this, &ZoneProcessor::HandleEnterZone);
    _worldDispatcher.Register(this, &ZoneProcessor::HandleLeaveZone);
}

void ZoneProcessor::RegistHandler()
{
    Regist(EZoneMsg::FromWorldStream, &ZoneProcessor::OnFromWorldStream);
    Regist(EZoneMsg::KillLoot, &ZoneProcessor::OnKillLoot);
}

void ZoneProcessor::OnKillLoot(const Core::OwnerId& /*owner*/, const KillLootBody& body)
{
    // 처치한 그 객체여야 한다: 나갔다 같은 id 로 다시 들어온 새 접속에 옛 보상을 주지 않는다(룻은 바닥에 남는다).
    // 경험치를 먼저 준다: 룻과 따로 작업 단위 하나라 룻 예외가 경험치를 되돌리지 않는다.
    if (const auto player = _zone->Units().FindPlayer(Common::UnitId{body.playerId.Value()}); player && player == body.killer.lock())
    {
        PlayerLevel::GrantKillExp(*player, *_zone, body.exp);
        PlayerLoot::GrantKillLoot(*player, *_zone, body.loots);
    }
}

void ZoneProcessor::OnFromWorldStream(const Core::OwnerId& /*owner*/, const FromWorldStreamBody& body)
{
    if (Common::DirectionOf(body.packetId) == Common::EPacketDirection::C2Z)
    {
        if (!_zone->Handle(body.playerId, body.packetId, body.payload, body.receivedAt))
        {
            // 입장 전·퇴장 뒤 패킷은 정상 경합이라 에러가 아니지만, 조용히 사라지면 원인을 못 찾아 남긴다.
            LOG.Debug(ELogCategory::Zone, "존에 없는 사람의 패킷")
                .KV("Zone", _zone->GetZoneId()).KV("PlayerId", body.playerId)
                .KV("PacketId", static_cast<uint16_t>(body.packetId));
        }
        return;
    }

    _worldDispatcher.Dispatch(body.packetId,
                              WorldStreamContext{.playerId = body.playerId, .clientSessionId = body.clientSessionId},
                              body.payload);
}

void ZoneProcessor::HandleEnterZone(const WorldStreamContext& context, Common::W2ZEnterZone&& packet)
{
    const auto clientSessionId = context.clientSessionId;
    const auto playerId = context.playerId;
    const Common::UnitId unitId{playerId.Value()};

    auto player = _zone->Units().FindPlayer(unitId);
    if (player)
    {
        // 되돌아왔다(World 가 갈 곳을 못 찾음). 패킷의 콘텐츠(World 캐시 사본)는 안 쓴다: 아직 World 에 안 닿은 변경을 과거로 되돌린다.
        // 순서: 통지 -> 존 이동 표시 해제 -> 전체 시야. 클라이언트는 입장 통지에서 시야를 비우고, 표시가 서 있는 동안은 시야 변화가 안 나간다.
        player->Get<MoveComponent>().WLock()->Teleport(packet.head.x, packet.head.y);
        SendEnterZoneNotify(clientSessionId, playerId);
        SendPlayerSnapshot(clientSessionId, *player);
        player->EndZoneCrossing();
        _zone->SendFullView(*player);
        // 표시가 서 있던 동안 본인 HP·MP 통지가 막혔다. 재현: ZoneFlowShopTest.ReturnedEntryResendsTheHpAndMpBlockedWhileCrossing
        CombatComponent::SendOwnResources(*_zone, *player);
    }
    else
    {
        // 모델 칸은 AddUnit 전에 다 채운다: 칸이 덜 찬 Player 를 다른 레인이 볼 길이 없게.
        player = std::make_shared<Player>(_zone->GetWorldLink(), ClientRoute{packet.gatewayLinkId, clientSessionId}, playerId,
                                          _zone->GetZoneId(), packet.head.x, packet.head.y,
                                          ClassSpecFor(playerId, packet.characterClass));
        PlayerContents::Init(*player, packet);
        player->SetBotKind(packet.botKind);
        player->Get<MoveComponent>().WLock()->RestoreRejects(packet.moveRejects);

        // 입장 통지를 AddUnit 전에 보낸다: 넣는 순간 다음 틱이 출현 통지를 보내는데, 그게 먼저 닿으면 클라이언트가
        // 입장 통지에서 시야를 비워 버린다(깜빡임 방지 순서).
        SendEnterZoneNotify(clientSessionId, playerId);
        SendPlayerSnapshot(clientSessionId, *player);
        // 새 존은 HP 가 다시 차 있다: 클라이언트가 옛 존의 HP 를 들고 있지 않게.
        CombatComponent::SendOwnResources(*_zone, *player);
        (void)_zone->Units().AddUnit(player);
    }

    LOG.Info(ELogCategory::Zone, "플레이어 입장")
        .KV("Zone", _zone->GetZoneId()).KV("PlayerId", playerId)
        .KV("Class", Common::ClassKeyOf(player->GetClassSpec().classId)).KV("Level", player->Get<LevelModel>().Get().level)
        .KV("Population", _zone->Units().GetPlayerCount());
}

void ZoneProcessor::HandleLeaveZone(const WorldStreamContext& context, const Common::W2ZLeaveZone& packet)
{
    const auto playerId = context.playerId;
    const Common::UnitId unitId{playerId.Value()};

    if (const auto player = _zone->Units().FindPlayer(unitId); player)
    {
        // 독점 잠금 안에서 얼리고 지운다: 열려 있는 변경(틱의 우편 만료)은 전송까지 기다리고 뒤의 변경은 멈춰,
        // 아래 퇴장 완료가 이 사람의 마지막 변경보다 먼저 나가지 않는다.
        const auto contentLock = player->LockContentExclusive();
        player->PrepareLeave(packet.reason);   // 존 이동이면 시야 갱신이 사라짐 대신 고스트로 바꿔 끼운다
        _zone->Units().RemoveUnit(unitId);

        LOG.Info(ELogCategory::Zone, "플레이어 퇴장")
            .KV("Zone", _zone->GetZoneId()).KV("PlayerId", playerId)
            .KV("Population", _zone->Units().GetPlayerCount());

        // 이 존에서 생긴 것이 있을 때만 남긴다(넘겨받은 누적만으로는 존 이동마다 같은 줄이 된다). ZoneRejects·Dropped 는 존마다 더하면
        // 중복 없이 접속 후 전체다: 존 이동 요청 뒤 이 존에서 난 거절은 새 존으로 넘긴 누적에는 빠지지만 이 줄의 ZoneRejects 에는 있다.
        if (const auto stats = player->Get<MoveComponent>()->GetRejectStats(); stats.HasZoneActivity())
        {
            LOG.Info(ELogCategory::Zone, "퇴장 시 이동 거절 누적")
                .KV("Zone", _zone->GetZoneId()).KV("PlayerId", playerId).KV("Reason", static_cast<uint32_t>(packet.reason))
                .KV("Rejects", stats.rejects).KV("Carried", stats.carried).KV("ZoneRejects", stats.InZone())
                .KV("Dropped", stats.dropped).KV("Suppressed", stats.suppressed);
        }
    }

    // 없었어도 응답한다: World 는 이 응답이 와야 캐시를 지운다(Z2WLeaveZoneDone 주석).
    // 같은 사람의 UnitOfWork 전송은 이 레인에서 이미 끝나 그 뒤에 나간다.
    if (const auto worldSession = _zone->GetWorldLink().Get(); worldSession)
    {
        Common::SendPlayerStream(worldSession, PacketId::Z2WPlayerStream, playerId, context.clientSessionId,
                                 Common::Z2WLeaveZoneDone{.zoneId = _zone->GetZoneId()});
    }
}

void ZoneProcessor::SendEnterZoneNotify(const Core::SessionId clientSessionId,
                                        const Common::PlayerId playerId) const
{
    const Common::Z2CEnterZoneNotify notify{.playerId = playerId, .zoneId = _zone->GetZoneId()};

    Common::AssertDirection<Common::Z2CEnterZoneNotify, Common::EPacketDirection::Z2C>();
    _zone->SendToClient(clientSessionId, Common::Z2CEnterZoneNotify::kPacketId, Common::ToBytes(notify));
}

void ZoneProcessor::SendPlayerSnapshot(const Core::SessionId clientSessionId, const Player& player) const
{
    // 입장 통지 바로 뒤 같은 길로 보낸다: 클라이언트는 입장 통지에서 비우고 이것으로 채운 뒤 이어 오는 Z2CTaskResult 를 적용한다.
    // 콘텐츠마다 한 문장씩 채운다(OutSnapshot): 구조체 초기화 한 식에서 여러 잠금을 잡으면 한 식 두 잠금(교착 패턴)이 된다.
    Common::Z2CPlayerSnapshot snapshot{};
    PlayerContents::OutSnapshot(player, snapshot);
    Common::FitSnapshotMails(snapshot);

    Common::AssertDirection<Common::Z2CPlayerSnapshot, Common::EPacketDirection::Z2C>();
    _zone->SendToClient(clientSessionId, Common::Z2CPlayerSnapshot::kPacketId, Common::ToBytes(snapshot));
}
