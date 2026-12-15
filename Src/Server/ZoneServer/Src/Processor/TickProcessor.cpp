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
    auto& perf = _zone->Perf();
    if (body.gate != nullptr)
    {
        // 틱 앞에서 푼다: 이 틱이 도는 동안 온 박자가 다음 틱 하나를 넣게(밀려도 큐에는 하나뿐).
        body.gate->isQueued.store(false, std::memory_order_release);
        perf.AddTickMerged(body.gate->mergedBeats.exchange(0, std::memory_order_relaxed));
    }
    const bool isTimed = perf.IsEnabled();
    const auto startedAt = isTimed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (isTimed && body.scheduledAt != std::chrono::steady_clock::time_point{})
    {
        perf.RecordLag(startedAt - body.scheduledAt);
    }

    const UnitTickContext context{body.nowUt, body.deltaSeconds, CombatComponent::Clock::now(), _zone.get()};
    _zone->Tick(context);
    const auto zoneTickedAt = isTimed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    // 이번 틱 통지를 10ms 주기 Flush 를 기다리지 않고 바로 내보낸다. 같은 BROADCAST 레인이라 위에서 넣은 팬아웃 뒤에 처리된다.
    const auto target = Ids().ZoneTarget(_zone->GetZoneId());
    Core::PushMsg<Core::EProducerType::Broadcast>(EZoneMsg::FanoutFlush, target.broadcast, target.broadcastOwner);

    // 순회가 끝난 뒤에 처리한다: 병렬 순회 중에 핸드오프 요청을 보내면 MoveComponent 잠금을 쥔 채 post 하게 된다.
    for (const auto& crossing : _zone->TakeCrossings())
    {
        RequestZoneTransfer(crossing.unitId, crossing.x, crossing.y);
    }

    // 처치자 BASIC 레인으로 넘긴다: 지갑·가방은 그 레인 전용이다(줍기와 같은 UoW 길).
    for (auto& killLoot : _zone->TakeKillLoots())
    {
        auto killLootBody = ToKillLootBody(std::move(killLoot));
        const Core::OwnerId owner{killLootBody.playerId.Value()};
        Core::PushMsg<Core::EProducerType::Basic>(EZoneMsg::KillLoot, target.basic, owner, std::move(killLootBody));
    }

    if (isTimed)
    {
        const auto endedAt = std::chrono::steady_clock::now();
        perf.AddPhase(ZonePerf::EPhase::After, endedAt - zoneTickedAt);
        perf.RecordTick(endedAt - startedAt);
    }
}

Common::Z2WZoneTransfer TickProcessor::ToZoneTransfer(const Common::ZoneId from, const Player& player, const float x,
                                                      const float y)
{
    return Common::Z2WZoneTransfer{
        // 보내는 쪽 존이다(목표가 아니다)
        .zoneId = from,
        .x = x,
        .y = y,
        .moveRejects = player.Get<MoveComponent>()->GetRejects(),
    };
}

KillLootBody TickProcessor::ToKillLootBody(KillLoot&& killLoot)
{
    return KillLootBody{.playerId = killLoot.killer, .killer = std::move(killLoot.killerObject),
                        .loots = std::move(killLoot.loots),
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
        // 신고와 여기 사이에 퇴장했다(PrepareLeave 가 존 이동 표시를 세운 채 컨테이너에서 뺐다).
        return;
    }

    const auto worldSession = _zone->GetWorldLink().Get();
    if (!worldSession)
    {
        // 풀어서 다음 틱에 다시 시도하게 한다: 안 풀면 링크가 돌아와도 영영 경계에 갇힌다.
        // 본인 HP·MP 도 같은 링크라 여기서는 보내지 못한다: 다음 존 이동의 새 존 입장이 맞춘다.
        // 재현: ZoneFlowTest.CrossingWithoutAWorldLinkReleasesTheMarkAndTheNextCrossingAfterTheLinkReturnsIsSent
        player->EndZoneCrossing();
        return;
    }

    const auto packet = ToZoneTransfer(_zone->GetZoneId(), *player, x, y);

    // 독점 잠금을 쥐고 보낸다: 앞서 열린 변경은 전송까지 끝났고 뒤에 열리는 변경은 이동 중을 보고 거절되어,
    // World 가 만드는 스냅샷에 떠난 존의 변경이 빠지지 않는다(Unit::LockContentShared 주석).
    {
        const auto contentLock = player->LockContentExclusive();
        Common::SendPlayerStream(worldSession, PacketId::Z2WPlayerStream, player->GetPlayerId(),
                                 player->GetClientSessionId(), packet);
    }

    LOG.Debug(ELogCategory::Zone, "존 이동 요청")
        .KV("Zone", _zone->GetZoneId()).KV("PlayerId", player->GetPlayerId())
        .KV("X", x).KV("Y", y);
}
