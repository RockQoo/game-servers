#include "pch.h"
#include "Processor/TickProcessor.h"

#include "Player/Player.h"
#include "Processor/ProcessorIds.h"
#include "Processor/ZoneMsg.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/PacketId.h"

TickProcessor::TickProcessor(Zone::SPtr zone)
    : _zone(std::move(zone))
{
}

void TickProcessor::RegistHandler()
{
    Regist(EZoneMsg::ZoneTick, &TickProcessor::OnZoneTick);
    Regist(EZoneMsg::GhostSync, &TickProcessor::OnGhostSync);
}

void TickProcessor::OnZoneTick(const Core::OwnerId& /*owner*/, const ZoneTickBody& body)
{
    // 부하 지표(켜졌을 때만): 박자보다 늦은 정도와 틱 한 번 전체 시간. 틱 뒤 일(아래)은 단계 After 로 따로 센다.
    auto& perf = _zone->Perf();
    const bool timed = perf.IsEnabled();
    const auto startedAt = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (timed && body.scheduledAt != std::chrono::steady_clock::time_point{})
    {
        perf.lag.Record(startedAt - body.scheduledAt);
    }

    const UnitTickContext context{body.nowUt, body.deltaSeconds, CombatComponent::Clock::now(), _zone.get()};
    _zone->Tick(context);
    const auto zoneTickedAt = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    // 이번 틱의 통지(출현·사라짐·이동)를 10ms 주기 Flush 를 기다리지 않고 바로 내보낸다. 같은 BROADCAST 레인이라
    // 위에서 넣은 팬아웃 뒤에 처리된다.
    const auto target = Ids().ZoneTarget(_zone->GetZoneId());
    Core::PushMsg<Core::EProducerType::Broadcast>(EZoneMsg::FanoutFlush, target.broadcast, target.broadcastOwner);

    // 경계를 넘은 사람은 **순회가 끝난 뒤에** 처리한다. 핸드오프 요청은 소켓 전송을
    // 일으키는데, 병렬 순회 중에 그걸 하면 MoveComponent 잠금을 쥔 채 post 하게 된다.
    for (const auto& crossing : _zone->TakeCrossings())
    {
        RequestZoneTransfer(crossing.unitId, crossing.x, crossing.y);
    }

    // 이번 틱에 플레이어가 죽인 몬스터의 룻을 처치자의 BASIC 레인으로 넘긴다(그 레인이 줍기와 같은 UoW 로 넣는다).
    for (auto& killLoot : _zone->TakeKillLoots())
    {
        auto killLootBody = ToKillLootBody(std::move(killLoot));
        const Core::OwnerId owner{killLootBody.playerId.Value()};
        Core::PushMsg<Core::EProducerType::Basic>(EZoneMsg::KillLoot, target.basic, owner, std::move(killLootBody));
    }

    if (timed)
    {
        const auto endedAt = std::chrono::steady_clock::now();
        perf.AddPhase(ZonePerf::EPhase::After, endedAt - zoneTickedAt);
        perf.tick.Record(endedAt - startedAt);
    }
}

KillLootBody TickProcessor::ToKillLootBody(KillLoot&& killLoot)
{
    return KillLootBody{.playerId = killLoot.killer, .killer = std::move(killLoot.killerObject), .loots = std::move(killLoot.loots),
                        .exp = killLoot.exp};
}

void TickProcessor::OnGhostSync(const Core::OwnerId& /*owner*/, const Common::W2ZGhostSync& sync)
{
    _zone->ReceiveGhostSync(sync);
}

void TickProcessor::RequestZoneTransfer(const Common::UnitId unitId, const float x, const float y) const
{
    const auto player = _zone->Units().FindPlayer(unitId);
    if (!player)
    {
        // 신고와 여기 사이에 퇴장했다. 존 이동 잠금도 그때 같이 풀렸다.
        return;
    }

    const auto worldSession = _zone->GetWorldLink().Get();
    if (!worldSession)
    {
        // 링크가 끊겨 요청을 못 보냈다. 잠금을 풀어 다음 틱에 다시 시도하게 한다 --
        // 안 풀면 이 사람은 링크가 돌아와도 영영 경계에 갇힌다.
        player->EndZoneCrossing();
        return;
    }

    const Common::Z2WZoneTransfer packet{
        .zoneId = _zone->GetZoneId(),   // 보내는 쪽 존이다(목표가 아니다)
        .x = x,
        .y = y,
    };

    // **독점 잠금을 쥐고 보낸다.** 잠금 전에 열린 변경(BASIC 의 우편 요청)은 전송까지 끝난
    // 뒤이고, 잠금 뒤에 열리는 변경은 이동 중인 것을 보고 거절된다. 그래서 World 가 이 요청을
    // 받아 만드는 스냅샷에 떠난 존의 변경이 빠지지 않는다(Unit::LockContentShared 주석).
    {
        const auto contentLock = player->LockContentExclusive();
        Common::SendPlayerStream(worldSession, PacketId::Z2WPlayerStream, player->GetPlayerId(),
                                 player->GetClientSessionId(), packet);
    }

    LOG.Debug(ELogCategory::Zone, "존 이동 요청")
        .KV("Zone", _zone->GetZoneId()).KV("PlayerId", player->GetPlayerId())
        .KV("X", x).KV("Y", y);
}
