#include "pch.h"
#include "Zone/Zone.h"

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Processor/ProcessorIds.h"
#include "Processor/ZoneMsg.h"
#include "Unit/GhostUnit.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

// 띠가 칸 크기의 배수라 격자를 넓혀도 존 안의 칸 경계는 같은 자리다.
static_assert(Common::kGhostBand == AoiGrid::kCellSize * AoiGrid::kViewRadius,
              "고스트 띠는 시야 5x5 의 반지름이다 -- 경계 칸에 선 사람이 보는 가장 먼 곳까지 옆 존을 복제한다");

// 이게 성립해야 판정 순간 경계 너머 공격자가 대상 Near 안에 서고 범위 기술 대상 찾기도 시전자 Near 만 보면 된다.
// 여유가 한 번만 붙어야 한다: 원+대상 조준 여유는 SkillArea::AimWithinRange 가 중심을 당겨 없앤다.
static_assert(Common::kMaxPlayerAttackRange + Common::kGhostRangeSlack + Common::kClientLagSlack <= AoiGrid::kCellSize,
              "플레이어 기술이 닿는 곳 상한 + 여유가 시야 한 칸을 넘으면 판정 순간 경계 너머 공격자가 대상의 Near 밖에 선다");

Zone::Zone(const ZoneDef& def, Core::SessionHolder& worldLink)
    : _def(def)
    , _worldLink(worldLink)
    , _aoi(def.xMin - Common::kGhostBand, def.xMax + Common::kGhostBand,
           def.yMin - Common::kGhostBand, def.yMax + Common::kGhostBand)
{
}

void Zone::SetLimits(const ZoneLimits& limits) noexcept
{
    _limits = limits;

    // 월드 바깥 변 쪽에는 받을 존이 없어 그 변은 띠에서 뺀다(받을 곳 없는 직렬화·업로드). 자세히: Docs/ghost.html
    constexpr auto kOpen = std::numeric_limits<float>::infinity();
    auto inner = Common::ZoneRect{_def.xMin, _def.xMax, _def.yMin, _def.yMax}.Inflated(-Common::kGhostBand);
    inner.xMin = _def.xMin <= limits.world.xMin ? -kOpen : inner.xMin;
    inner.xMax = _def.xMax >= limits.world.xMax ? kOpen : inner.xMax;
    inner.yMin = _def.yMin <= limits.world.yMin ? -kOpen : inner.yMin;
    inner.yMax = _def.yMax >= limits.world.yMax ? kOpen : inner.yMax;
    _ghostInner = inner;
}

void Zone::Tick(const UnitTickContext& context)
{
    const bool isTimed = _perf.IsEnabled();
    auto mark = isTimed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const auto lap = [&](const ZonePerf::EPhase phase)
    {
        if (isTimed)
        {
            const auto now = std::chrono::steady_clock::now();
            _perf.AddPhase(phase, now - mark);
            mark = now;
        }
    };

#ifndef NDEBUG
    _unitsTicking.store(true);
#endif
    _unitContainer.Tick(context, _unitTickPool);
#ifndef NDEBUG
    _unitsTicking.store(false);
#endif
    lap(ZonePerf::EPhase::Units);

    // 경계 너머 타격(Incoming)은 조각의 나머지와 달리 지금 꺼내 바로 아래 Resolve 에서 깎는다(UpdateAoi 에서 넣으면 한 틱 늦다).
    for (auto& sync : _pendingGhostSyncs)
    {
        for (const auto& hit : std::exchange(sync.hits, {}))
        {
            if (hit.targetZone == _def.zoneId)
            {
                _combat.EnqueueIncoming(hit);
            }
        }
    }

    // 병렬 틱이 끝난 뒤 이 스레드 하나만 HP 를 깎는다.
    _combat.Resolve(context.now);
    lap(ZonePerf::EPhase::Resolve);

    // Resolve 뒤라 같은 틱에 맞은 몬스터는 이미 어그로가 있어 부름을 받지 않는다(때린 사람이 먼저).
    ApplyAssists();

    _spawner.Tick(context.now);
    _loots.Tick(context.now);
    lap(ZonePerf::EPhase::Spawn);

    // 순회가 끝난 뒤에 확정한다: 위로 올라가면 병렬 순회 중에 목록이 바뀌어 raw 포인터가 매달린다.
    const auto changes = _unitContainer.OnEndTick();
    lap(ZonePerf::EPhase::EndTick);

    // 위치가 이번 틱 값으로 확정된 뒤에 맞춘다.
    UpdateAoi(changes);
    lap(ZonePerf::EPhase::Aoi);

    // 시야가 이번 틱 값으로 맞은 뒤에 올린다.
    if (_isGhostEnabled)
    {
        SendGhostSync();
    }
    lap(ZonePerf::EPhase::Ghost);
    if (isTimed)
    {
        StorePerfCounts();
    }
    if (_tickCount % kBoundaryHitLogTicks == kBoundaryHitLogTicks - 1)
    {
        LogBoundaryHits();
        LogCasts();
    }
    ++_tickCount;
}

void Zone::StorePerfCounts()
{
    // 컨테이너가 편입·파괴 때 고쳐 둔 수를 옮기기만 해 매 틱 해도 된다(전 유닛 순회 없음).
    _perf.StoreCounts(_unitContainer.GetReadiedCount(Unit::EType::Player),
                      _unitContainer.GetReadiedCount(Unit::EType::Monster),
                      _unitContainer.GetReadiedCount(Unit::EType::Loot), static_cast<uint32_t>(_ghosts.size()));
}

void Zone::LogBoundaryHits()
{
    const auto outgoing = std::exchange(_outgoingStats, {});
    const auto incoming = _combat.TakeIncomingStats();
    const auto unreadable = std::exchange(_unreadableGhostNotifies, 0);
    if (outgoing.sent == 0 && outgoing.dropped == 0 && incoming.applied == 0 && incoming.dropped == 0
        && unreadable == 0)
    {
        return;
    }
    // 버림 비율이 크면 존 이동 중 타격을 새 주인 존으로 넘겨주기로 바꾼다(Docs/zone-boundary-combat.html ③).
    LOG.Info(ELogCategory::Zone, "경계 타격")
        .KV("Zone", _def.zoneId).KV("Sent", outgoing.sent).KV("DroppedAtSource", outgoing.dropped)
        .KV("Applied", incoming.applied).KV("DroppedAtTarget", incoming.dropped).KV("UnreadableNotify", unreadable);
}

void Zone::LogCasts()
{
    const auto casts = _combat.TakeCastStats();
    const auto reflectKills = _combat.TakeReflectKills();
    const auto dodgedHits = _combat.TakeDodgedHits();
    const auto killLoots = std::exchange(_killLootOffered, 0);
    const auto killExps = std::exchange(_killExpOffered, 0);
    if (casts.started == 0 && casts.fired == 0 && casts.canceled == 0 && reflectKills == 0 && killLoots == 0
        && killExps == 0 && dodgedHits == 0)
    {
        return;
    }
    LOG.Info(ELogCategory::Zone, "시전")
        .KV("Zone", _def.zoneId).KV("Started", casts.started).KV("Fired", casts.fired).KV("Canceled", casts.canceled)
        .KV("ReflectKills", reflectKills).KV("KillLootOffered", killLoots).KV("KillExpOffered", killExps)
        .KV("DodgedHits", dodgedHits);
}

void Zone::OfferKillLoot(const Common::UnitId killer, const PendingHit::ERoute route, const bool isReflectKill,
                         std::vector<Common::UnitId>&& loots, const int32_t exp)
{
    if (_killLootGrant == EKillLootGrant::Off || (_killLootGrant == EKillLootGrant::Reflect && !isReflectKill))
    {
        loots.clear();
    }
    if (loots.empty() && exp <= 0)
    {
        return;
    }
    // 경계 너머 처치자는 지갑·가방이 다른 존에 있다(같은 프로세스 안 옆 존이어도 같다). World 를 거쳐 넘기면 존 이동·실패 되돌리기 길이 새로 생겨 바닥에 둔다.
    if (route != PendingHit::ERoute::Local)
    {
        return;
    }
    const auto player = _unitContainer.FindPlayer(killer);
    if (!player)
    {
        // 처치자가 몬스터이거나 이미 이 존을 떠났다
        return;
    }
    if (!loots.empty())
    {
        ++_killLootOffered;
    }
    if (exp > 0)
    {
        ++_killExpOffered;
    }
    _killLoots.push_back(
        KillLoot{.killer = player->GetPlayerId(), .killerObject = player, .loots = std::move(loots), .exp = exp});
}

std::shared_ptr<const GhostUnit> Zone::FindGhost(const Common::UnitId unitId) const
{
    const auto unit = _aoi->Find(unitId);
    if (!unit || unit->GetType() != Unit::EType::Ghost)
    {
        return nullptr;
    }
    return std::static_pointer_cast<const GhostUnit>(unit);
}

void Zone::NotifyAttack(Common::Z2CAttackNotify notify, const bool isKilled) const
{
    // 바이트를 고스트 이벤트와 같이 쓰므로 패킷 구조체를 받는 FanoutTo 를 쓰지 않는다.
    Common::AssertDirection<Common::Z2CAttackNotify, Common::EPacketDirection::Z2C>();
    notify.zoneId = GetZoneId();
    auto bytes = Common::ToBytes(notify);
    QueueGhostEvent<Common::Z2CAttackNotify>(notify.target, isKilled, bytes);
    auto sessions = isKilled ? SessionsVisible(notify.target) : SessionsNear(notify.target);
    AddAttackerSession(sessions, notify.attacker);
    FanoutTo(std::move(sessions), Common::Z2CAttackNotify::kPacketId, std::move(bytes));
}

void Zone::AddAttackerSession(std::vector<ClientRoute>& sessions, const Common::UnitId attackerId) const
{
    const auto attacker = _unitContainer.FindUnit(attackerId);
    if (!attacker || !attacker->IsPlayer() || attacker->IsCrossingZone())
    {
        return;
    }
    if (const auto session = attacker->GetClientRoute(); !std::ranges::contains(sessions, session))
    {
        sessions.push_back(session);
    }
}

void Zone::QueueGhostEventBytes(const Common::UnitId unitId, const bool isVisibleRange, const PacketId packetId,
                           const std::vector<byte>& payloadBytes) const
{
    if (!_isGhostEnabled)
    {
        return;
    }

    const auto unit = _unitContainer.FindUnit(unitId);
    if (!unit)
    {
        return;
    }
    const auto position = unit->GetPosition();
    if (_ghostInner.Contains(position.x, position.y))
    {
        return;
    }

    _ghostEvents.Push(Common::GhostEvent{
        .subject = unitId,
        .position = position,
        .visibleRange = isVisibleRange,
        .innerPacketId = static_cast<uint16_t>(packetId),
        .payload = payloadBytes,
    });
}

std::vector<Common::Z2WGhostSync> Zone::BuildGhostSync(const int64_t sentAtUs)
{
    // 시체도 싣는다: 옆 존에서도 쓰러진 채로 보인다.
    std::vector<Common::GhostState> states;
    _unitContainer.ForEachReadied([&](const Unit& unit)
    {
        if (unit.GetType() != Unit::EType::Player && unit.GetType() != Unit::EType::Monster)
        {
            return;
        }
        // 띠 밖이 대부분이라 위치(이동 칸 잠금 한 번)로 먼저 거르고 띠 안만 전부 읽는다(Describe 는 잠금 두 번).
        if (const auto position = unit.GetPosition(); _ghostInner.Contains(position.x, position.y))
        {
            return;
        }
        states.push_back(Common::GhostState{unit.Describe(), unit.IsCrossingZone()});
    });

    auto events = _ghostEvents.TakeAll();

    // 고스트가 이미 없거나(띠를 떠남, 이 존으로 들어와 진짜가 됨) 이어받은 존이 없는 남겨 둔 고스트면 버린다(대상이 존을 옮기는 중).
    std::vector<Common::GhostHit> hits;
    for (const auto& hit : std::exchange(_outgoingHits, {}))
    {
        const auto ghost = _ghosts.find(hit.target);
        if (ghost == _ghosts.end() || !ghost->second.source.IsValid() || ghost->second.lingerTicks != 0)
        {
            ++_outgoingStats.dropped;
            continue;
        }
        ++_outgoingStats.sent;
        hits.push_back(Common::GhostHit{
            .attacker = hit.attacker,
            .target = hit.target,
            .targetZone = ghost->second.source,
            .skill = hit.skill,
            .damage = hit.damage,
            .attackerAt = hit.attackerAt,
            .targetAt = hit.targetAt,
        });
    }

    // 띠가 비었어도 한 조각은 보낸다: 받는 존은 그 조각을 보고 띠를 떠난 고스트를 지운다.
    const auto chunkCount = std::max(
        {size_t{1}, (states.size() + Common::Z2WGhostSync::kMaxUnits - 1) / Common::Z2WGhostSync::kMaxUnits,
         (events.size() + Common::Z2WGhostSync::kMaxEvents - 1) / Common::Z2WGhostSync::kMaxEvents,
         (hits.size() + Common::Z2WGhostSync::kMaxHits - 1) / Common::Z2WGhostSync::kMaxHits});
    std::vector<Common::Z2WGhostSync> chunks;
    chunks.reserve(chunkCount);
    for (size_t index = 0; index < chunkCount; ++index)
    {
        Common::Z2WGhostSync chunk{
            .zoneId = _def.zoneId,
            .channel = _def.channel,
            .tickSeq = _tickCount,
            .sentAtUs = sentAtUs,
            .last = index + 1 == chunkCount,
        };
        const auto take = [index](auto& from, const size_t limit, auto& to)
        {
            const auto begin = std::min(from.size(), index * limit);
            const auto end = std::min(from.size(), begin + limit);
            to.assign(std::make_move_iterator(from.begin() + static_cast<ptrdiff_t>(begin)),
                      std::make_move_iterator(from.begin() + static_cast<ptrdiff_t>(end)));
        };
        take(states, Common::Z2WGhostSync::kMaxUnits, chunk.units);
        take(events, Common::Z2WGhostSync::kMaxEvents, chunk.events);
        take(hits, Common::Z2WGhostSync::kMaxHits, chunk.hits);
        chunks.push_back(std::move(chunk));
    }
    return chunks;
}

void Zone::SendGhostSync()
{
    const auto sentAtUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    auto chunks = BuildGhostSync(sentAtUs);
    if (_ghostSyncObserver)
    {
        _ghostSyncObserver(std::move(chunks));
        return;
    }

    // 링크가 끊겼으면 이번 틱 몫은 버린다(상태 기반이라 다음 틱 조각이 다시 맞춘다).
    if (const auto worldSession = _worldLink.Get())
    {
        for (const auto& chunk : chunks)
        {
            Common::TrySendPacket(worldSession, chunk);
        }
    }
}

namespace
{
    // 칸 번호 + 이 값 = 칸 가운데(칸 단위)
    constexpr float kHalfCell = 0.5f;

    [[nodiscard]] std::vector<ClientRoute> ReceiversOf(const std::vector<Unit::SPtr>& units)
    {
        // 격자가 돌려준 목록만 센다. 여기서 만든 받는 사람 목록은 FanoutTo 로 move 되어 거기서 센다(두 번 세지 않게).
        Core::CountAlloc(Core::EAllocSite::Fanout, units.capacity() > 0 ? 1 : 0);
        return units
            | std::views::filter([](const auto& unit) { return unit->IsPlayer() && !unit->IsCrossingZone(); })
            | std::views::transform([](const auto& unit) { return unit->GetClientRoute(); })
            | std::ranges::to<std::vector>();
    }
}

std::vector<ClientRoute> Zone::SessionsNear(const Common::UnitId unitId) const
{
    return ReceiversOf(_aoi->Near(unitId));
}

std::vector<ClientRoute> Zone::SessionsVisible(const Common::UnitId unitId) const
{
    return ReceiversOf(_aoi->Visible(unitId));
}

void Zone::SendFullView(const Unit& viewer) const
{
    const auto viewerId = viewer.GetUnitId();
    const auto units = _aoi->Visible(viewerId)
        | std::views::filter([viewerId](const auto& unit) { return unit->GetUnitId() != viewerId; })
        | std::views::transform([](const auto& unit) { return unit->Describe(); })
        | std::ranges::to<std::vector>();

    FanoutChunked<Common::Z2CUnitAppear>(viewer.GetClientRoute(), units);
}

void Zone::SpawnMonsters(const std::span<const MonsterSpec* const> monsters)
{
    const auto count = static_cast<int32_t>(monsters.size());
    if (count == 0)
    {
        return;
    }

    // 나눈 칸 가운데가 든 시야 칸의 가운데로 옮긴다: 시야 칸 경계(25의 배수)에 떨어지면 경계 위에 서 있는데 안 보이는 몬스터가 생긴다.
    const auto perSide = static_cast<int32_t>(std::ceil(std::sqrt(static_cast<float>(count))));
    const float stepX = (_def.xMax - _def.xMin) / static_cast<float>(perSide);
    const float stepY = (_def.yMax - _def.yMin) / static_cast<float>(perSide);
    const auto toCellCenter = [](const float offset)
    {
        return (std::floor(offset / AoiGrid::kCellSize) + kHalfCell) * AoiGrid::kCellSize;
    };
    for (const auto index : std::views::iota(0, count))
    {
        const Common::Position home{
            _def.xMin + toCellCenter((static_cast<float>(index % perSide) + 0.5f) * stepX),
            _def.yMin + toCellCenter((static_cast<float>(index / perSide) + 0.5f) * stepY)};
        _spawner.AddSlot(*monsters[static_cast<size_t>(index)], home);
    }

    LOG.Info(ELogCategory::Zone, "몬스터 배치").KV("Zone", _def.zoneId).KV("Count", count);
}

// 자리마다 로그를 남기지 않는다: 존마다 수백 자리라 기동 로그를 덮는다(모은 수는 ZoneApp 이 남긴다).
void Zone::SpawnMonsterAt(const MonsterSpec& spec, const Common::Position home,
                          const std::optional<std::chrono::milliseconds> respawn,
                          const std::optional<std::chrono::milliseconds> corpse)
{
    _spawner.AddSlot(spec, home, respawn, corpse);
}

void Zone::RequestAssist(const Common::UnitId helper, const Common::UnitId target)
{
    _assists.Push(helper, target);
}

void Zone::ApplyAssists()
{
    for (const auto& [helper, target] : _assists.TakeAll())
    {
        if (const auto unit = _unitContainer.FindUnit(helper))
        {
            if (auto* const ai = unit->Find<MonsterAiComponent>())
            {
                ai->WLock()->OnCalledForHelp(target);
            }
        }
    }
}

void Zone::ReportCrossing(const Common::UnitId unitId, const float x, const float y)
{
    _crossings.Push(ZoneCrossing{unitId, x, y});
}

std::vector<ZoneCrossing> Zone::TakeCrossings()
{
    return _crossings.TakeAll();
}

bool Zone::TryHandle(const Common::PlayerId playerId, const PacketId packetId,
                     const std::span<const byte> payloadBytes, const std::chrono::steady_clock::time_point receivedAt)
{
    const auto player = _unitContainer.FindPlayer(Common::UnitId{playerId.Value()});
    if (!player)
    {
        return false;
    }

    player->Handle(*this, packetId, payloadBytes, receivedAt);
    return true;
}

void Zone::Fanout(const PacketId innerPacketId, std::vector<byte>&& payloadBytes,
                  const Core::SessionId excludeClientSessionId) const
{
    auto targets = _unitContainer.CollectClientRoutes();
    std::erase_if(targets, [excludeClientSessionId](const ClientRoute& route)
    {
        return route.clientSessionId == excludeClientSessionId;
    });
    FanoutTo(std::move(targets), innerPacketId, std::move(payloadBytes));
}

void Zone::FanoutTo(std::vector<ClientRoute>&& targets, const PacketId innerPacketId,
                    std::vector<byte>&& payloadBytes) const
{
    // 대상 목록(부른 쪽이 만든 것)은 여기서만 센다. 빈 vector 는 힙을 잡지 않아 용량 > 0 만 센다.
    Core::CountAlloc(Core::EAllocSite::Fanout,
                     (targets.capacity() > 0 ? 1 : 0) + (payloadBytes.capacity() > 0 ? 1 : 0));
    if (_fanoutRouteObserver)
    {
        _fanoutRouteObserver(targets);
    }
    if (_fanoutObserver)
    {
        const auto sessions = targets
            | std::views::transform([](const ClientRoute& route) { return route.clientSessionId; })
            | std::ranges::to<std::vector>();
        _fanoutObserver(sessions, innerPacketId, payloadBytes);
        return;
    }

    const auto target = Ids().ZoneTarget(_def.zoneId);
    if (!target.broadcast.IsValid() || targets.empty())
    {
        return;
    }

    Core::PushMsg<Core::EProducerType::Broadcast>(
        EZoneMsg::Fanout, target.broadcast, target.broadcastOwner,
        FanoutBody{std::move(targets), innerPacketId,
                   std::move(payloadBytes)});
}

void Zone::SendToClient(const Core::SessionId clientSessionId, const PacketId innerPacketId,
                        const std::span<const byte> payloadBytes) const
{
    const auto worldSession = _worldLink.Get();
    if (!worldSession)
    {
        return;
    }

    Common::SendRelay(worldSession, PacketId::Z2WRelay, clientSessionId, innerPacketId, payloadBytes);
}
