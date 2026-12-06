#include "pch.h"
#include "Processor/ZoneProcessor.h"

#include "Player/MailModel.h"
#include "Player/Player.h"
#include "Player/PlayerLevel.h"
#include "Player/PlayerLoot.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Data/GameData.h"

namespace
{
    // 입장 패킷의 직업 -> classes.csv 한 줄. World 가 DB 값(CHECK 로 1·2 만)을 실어 오므로 없을 일이 없지만, 어긋나면
    // (옛 World, 표에서 지운 직업) 들여보내지 않는 것보다 기본 직업 수치로 들여보내고 크게 남기는 쪽을 고른다 -- 막으면 그 계정은
    // 게임에 들어올 길이 없다. 기본 직업 줄은 ClassTable::Load 가 기동 때 있음을 보장한다.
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
    // 처치한 그 객체여야 한다. 모은 뒤 나갔으면(없음) 또는 나갔다 같은 id 로 다시 들어왔으면(다른 객체) 룻은 바닥에 남기고 경험치는 주지 않는다
    // (리뷰 R3 -- 새 접속에 옛 보상을 주지 않는다). 경험치를 먼저 준다: 룻과 따로 작업 단위 하나라 룻 예외가 경험치를 되돌리지 않는다.
    if (const auto player = _zone->Units().FindPlayer(Common::UnitId{body.playerId.Value()}); player && player == body.killer.lock())
    {
        PlayerLevel::GrantKillExp(*player, *_zone, body.exp);
        PlayerLoot::GrantKillLoot(*player, *_zone, body.loots);
    }
}

void ZoneProcessor::OnFromWorldStream(const Core::OwnerId& /*owner*/, const FromWorldStreamBody& body)
{
    // 클라이언트가 보낸 것이면 그 사람에게 내려보낸다. **여기서 Player 를 직접 찾지 않는
    // 이유**는 "누가 받는가"가 컨테이너의 일이고 "무엇을 하는가"가 그 유닛의 일이라서다.
    if (Common::DirectionOf(body.packetId) == Common::EPacketDirection::C2Z)
    {
        if (!_zone->Handle(body.playerId, body.packetId, body.payload))
        {
            // 아직 입장하지 않았거나 이미 퇴장한 사람의 패킷이다. 정상적으로 생기는
            // 경합이라 에러가 아니다 -- 다만 조용히 사라지면 원인을 못 찾으니 남긴다.
            LOG.Debug(ELogCategory::Zone, "존에 없는 사람의 패킷")
                .KV("Zone", _zone->GetZoneId()).KV("PlayerId", body.playerId)
                .KV("PacketId", static_cast<uint16_t>(body.packetId));
        }
        return;
    }

    // 존 자신에게 온 것(W2Z). 입장 패킷은 아직 Player 가 없는 쪽이라 여기서 갈린다.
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
        // **이 존으로 되돌아왔다.** 경계를 넘었는데 World 가 갈 곳을 못 찾아 되돌려 보낸
        // 경우다. 살아 있는 Player 가 권위이므로 패킷에 실려 온 콘텐츠는 쓰지 않는다 --
        // 그것은 World 캐시의 사본이고, 아직 World 에 도달하지 않은 변경이 있으면 오히려
        // 과거로 되돌린다.
        //
        // 클라이언트는 입장 통지를 받으면 시야를 비운다. 그래서 **통지 -> 이동 잠금 해제 -> 전체 시야** 순서다:
        // 잠금이 서 있는 동안은 이 사람에게 시야 변화가 나가지 않으므로, 통지보다 먼저 도착하는 출현이 없다.
        player->Get<MoveComponent>().WLock()->Teleport(packet.head.x, packet.head.y);
        SendEnterZoneNotify(clientSessionId, playerId);
        SendPlayerSnapshot(clientSessionId, *player);
        player->EndZoneCrossing();
        _zone->SendFullView(*player);
    }
    else
    {
        // 신규 입장이거나 다른 존에서 넘어온 것이다. **시작 상태는 전부 생성자로 들어간다** --
        // 존은 DB를 직접 읽지 않으므로 이 패킷(= World 캐시)이 유일한 출처다.
        // 패킷은 디스패처가 해석한 임시 객체라 우편 목록을 복사하지 않고 옮겨 간다.
        // 재화는 모델이 고정 필드에 읽어 넣기만 하므로 const& 로 충분하다.
        auto mailBox = std::make_shared<MailModel::RwLocked>(std::move(packet.mails));

        player = std::make_shared<Player>(_zone->GetWorldLink(), clientSessionId, playerId,
                                          _zone->GetZoneId(), packet.head.x, packet.head.y,
                                          std::move(mailBox), packet.currencies, std::move(packet.items),
                                          ClassSpecFor(playerId, packet.characterClass),
                                          LevelModel{packet.level, GetGameData().GetAll<LevelSpec>()});

        // **입장 통지를 넣기 전에 보낸다.** 넣는 순간 다음 틱이 이 사람을 격자에 올리고 둘레를 출현 통지로
        // 보내는데, 그게 입장 통지보다 먼저 도착하면 클라이언트가 입장 통지에서 시야를 비워 버린다.
        SendEnterZoneNotify(clientSessionId, playerId);
        SendPlayerSnapshot(clientSessionId, *player);
        _zone->Units().AddUnit(player);
    }

    LOG.Info(ELogCategory::Zone, "플레이어 입장")
        .KV("Zone", _zone->GetZoneId()).KV("PlayerId", playerId)
        .KV("Class", Common::ClassKeyOf(player->GetClassSpec().classId)).KV("Level", player->GetLevel().Get().level)
        .KV("Population", _zone->Units().GetPlayerCount());
}

void ZoneProcessor::HandleLeaveZone(const WorldStreamContext& context, const Common::W2ZLeaveZone& packet)
{
    const auto playerId = context.playerId;
    const Common::UnitId unitId{playerId.Value()};

    if (const auto player = _zone->Units().FindPlayer(unitId); player)
    {
        // **독점 잠금 안에서 얼리고 지운다.** 지금 열려 있는 변경(틱의 우편 만료)이 있으면
        // 그 전송이 끝날 때까지 기다리고, 그 뒤에 열리는 변경은 얼어 있는 것을 보고 멈춘다.
        // 그래서 아래 퇴장 완료가 이 사람의 마지막 변경보다 먼저 나가지 않는다.
        const auto contentLock = player->LockContentExclusive();
        player->PrepareLeave(packet.reason);   // 존 이동이면 시야 갱신이 사라짐 대신 고스트로 바꿔 끼운다
        _zone->Units().RemoveUnit(unitId);

        LOG.Info(ELogCategory::Zone, "플레이어 퇴장")
            .KV("Zone", _zone->GetZoneId()).KV("PlayerId", playerId)
            .KV("Population", _zone->Units().GetPlayerCount());
    }

    // **없었어도 응답한다.** World 는 이 응답이 와야 캐시를 지운다(Z2WLeaveZoneDone 주석).
    // 같은 사람의 요청 처리(UnitOfWork 전송)는 이 레인에서 이미 끝났으므로 그 뒤에 나간다.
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
    // 입장 통지 바로 뒤, 같은 길(Z2WRelay)로 보낸다 -- 클라이언트는 입장 통지에서 가진 것을 비우고 이것으로 채운 뒤
    // 이어 오는 Z2CTaskResult 를 그 위에 적용한다.
    // **잠금은 모델마다 한 문장씩.** 가방·우편함은 다른 객체라, 구조체 초기화 한 식 안에서 같이 읽으면 두 잠금 임시 객체가 식 끝까지
    // 함께 살아 한 식 두 잠금(교착 패턴, CLAUDE.md)이 된다. 각자 지역 변수로 읽고 옮겨 담는다.
    auto items = player.GetBag()->Snapshot();
    auto mails = (*player.GetMailBox())->Snapshot();
    Common::Z2CPlayerSnapshot snapshot{
        .level = player.GetLevel().Get(),   // 레벨은 BASIC 전용 모델이라 잠금 없이(이 처리기는 그 사람의 BASIC 레인이다)
        .currencies = player.GetWallet().Snapshot(),
        .items = std::move(items),
        .mails = std::move(mails),
    };
    Common::FitSnapshotMails(snapshot);

    Common::AssertDirection<Common::Z2CPlayerSnapshot, Common::EPacketDirection::Z2C>();
    _zone->SendToClient(clientSessionId, Common::Z2CPlayerSnapshot::kPacketId, Common::ToBytes(snapshot));
}
