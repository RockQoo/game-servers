#include "pch.h"
#include "Zone/Zone.h"

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Processor/ProcessorIds.h"
#include "Processor/ZoneMsg.h"
#include "Unit/GhostUnit.h"

#include "Server/Common/Gen/Bot.h"
#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace
{
    // 목록(Common::GhostNotifies)의 패킷마다 하나씩: 목록에 더하고 여기를 빠뜨리면 ReadGhostNotify 가 빌드되지 않는다.
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CAttackNotify& packet) noexcept { return packet.target; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CRespawnNotify& packet) noexcept { return packet.unitId; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CSkillNotify& packet) noexcept { return packet.caster; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CLevelUpNotify& packet) noexcept { return packet.unitId; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CBotStateNotify& packet) noexcept { return packet.unitId; }
    // 열거 필드 없음
    [[nodiscard]] bool HasKnownValues(const Common::Z2CAttackNotify& /*packet*/) noexcept { return true; }
    // 열거 필드 없음
    [[nodiscard]] bool HasKnownValues(const Common::Z2CRespawnNotify& /*packet*/) noexcept { return true; }
    [[nodiscard]] bool HasKnownValues(const Common::Z2CSkillNotify& packet) noexcept
    {
        return Common::IsKnown(packet.phase);
    }
    // 열거 필드 없음
    [[nodiscard]] bool HasKnownValues(const Common::Z2CLevelUpNotify& /*packet*/) noexcept { return true; }
    [[nodiscard]] bool HasKnownValues(const Common::Z2CBotStateNotify& packet) noexcept
    {
        return packet.botKind != Common::EBotKind::None && Common::IsKnown(packet.botKind)
            && Common::IsKnown(packet.botState);
    }

    struct GhostNotifyView
    {
        // GhostEvent::subject 와 같아야 넘긴다
        Common::UnitId subject;
        // 공격 통지만
        std::optional<Common::UnitId> attacker;
    };

    // 더 긴 본문은 FromBytes 규칙대로 통과한다(뒤에 붙은 것은 이 빌드가 모르는 새 필드일 수 있다).
    [[nodiscard]] std::optional<GhostNotifyView> ReadGhostNotify(const PacketId packetId,
                                                                 const std::span<const byte> payloadBytes)
    {
        std::optional<GhostNotifyView> view;
        Common::GhostNotifies::ForEach([&]<typename TPacket>(std::type_identity<TPacket>)
        {
            if (TPacket packet{};
                packetId == TPacket::kPacketId && Common::FromBytes(packet, payloadBytes) && HasKnownValues(packet))
            {
                view = GhostNotifyView{.subject = SubjectOf(packet)};
                if constexpr (std::is_same_v<TPacket, Common::Z2CAttackNotify>)
                {
                    view->attacker = packet.attacker;
                }
            }
        });
        return view;
    }
}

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

void Zone::UpdateAoi(const UnitContainer::TickChanges& changes)
{
    // 사라짐 -> 출현 -> 이동 순으로 보낸다: 처음 보는 유닛의 이동이 출현보다 먼저 가면 받는 쪽이 버린다.
    // 같은 틱에 출현 -> 사라짐이면 사라짐을 넣을 때 앞의 출현을 지워 마지막 상태(안 보임)가 남게 한다.
    struct Batch
    {
        std::vector<Common::UnitId> disappearedIds;
        std::vector<Common::UnitAppearInfo> appearedInfos;
        ClientRoute route;
    };
    std::unordered_map<Core::SessionId, Batch> batches;
    const auto batchOf = [&batches](const ClientRoute route) -> Batch&
    {
        auto& batch = batches[route.clientSessionId];
        batch.route = route;
        return batch;
    };
    const bool isFarTick = _tickCount % _farMoveTicks == 0;
    const bool shouldCountMoves = _perf.IsEnabled();
    ZonePerf::MoveCounts moveCounts;

    // 존 이동 중인 사람은 새 존이 시야를 다시 채우므로 받지 않는다.
    const auto receiverOf = [](const Unit& observer) -> std::optional<ClientRoute>
    {
        if (!observer.IsPlayer() || observer.IsCrossingZone())
        {
            return std::nullopt;
        }
        return observer.GetClientRoute();
    };
    const auto addAppear = [&](const Unit& observer, const Unit& subject)
    {
        if (const auto session = receiverOf(observer))
        {
            batchOf(*session).appearedInfos.push_back(subject.Describe());
        }
    };
    // 한 유닛을 여러 사람에게 보일 때(들어온 쪽)는 처음 필요할 때 한 번만 읽는다: Describe 는 유닛 칸 잠금을 두 번 잡는다.
    const auto addAppearOf =
        [&](const Unit& observer, const Unit& subject, std::optional<Common::UnitAppearInfo>& described)
    {
        if (const auto session = receiverOf(observer))
        {
            if (!described)
            {
                described = subject.Describe();
            }
            batchOf(*session).appearedInfos.push_back(*described);
        }
    };
    const auto addDisappear = [&](const Unit& observer, const Common::UnitId subjectId)
    {
        if (const auto session = receiverOf(observer))
        {
            auto& batch = batchOf(*session);
            std::erase_if(batch.appearedInfos, [subjectId](const auto& info) { return info.unitId == subjectId; });
            batch.disappearedIds.push_back(subjectId);
        }
    };

    // 이동 통지는 받는 사람이 선 칸마다 한 번 만든다: 시야는 칸 거리만으로 정해져 같은 칸 사람은 같은 목록을 받는다.
    // 목록 순서는 유닛을 훑은 순서다. 훑는 도중 칸을 옮긴 사람은 자기 차례 앞 유닛은 옛 칸, 뒤 유닛은 새 칸 기준으로 받으므로 따로 만든다.
    struct Mover
    {
        Common::UnitMove entry;
        AoiGrid::Cell cell;
        bool hasMoved{};
        bool hasFarMoved{};
        bool isCounted{};
        bool isPlayer{};
    };
    struct CellChange
    {
        AoiGrid::Cell from;
        size_t firstMoverAtNewCell{};
    };
    struct MoveGroup
    {
        std::vector<ClientRoute> routes;
        std::vector<Common::UnitMove> moves;
    };
    struct MovedReceiver
    {
        ClientRoute route;
        AoiGrid::Cell from;
        AoiGrid::Cell to;
        size_t firstMoverAtNewCell{};
        std::vector<Common::UnitMove> moves;
    };
    std::vector<Mover> movers;
    std::unordered_map<Common::UnitId, CellChange> cellChanges;
    std::vector<MoveGroup> moveGroups;
    std::vector<MovedReceiver> movedReceivers;

    // 격자를 바꾸며 생긴 출현·사라짐은 일어난 순서대로 기록만 하고, 받는 사람별 통에는 쓰기 잠금을 놓은 뒤 넣는다
    // (통 할당과 Describe 의 유닛 칸 잠금을 격자 쓰기 잠금 밖으로). 격자가 돌려준 목록을 그대로 옮겨 담아 유닛이 살아 있게 한다.
    struct LeaveRecord
    {
        Common::UnitId unitId;
        std::vector<Unit::SPtr> observers;
    };
    struct EnterRecord
    {
        Unit::SPtr unit;
        std::vector<Unit::SPtr> others;
    };
    // 고스트 자리에 진짜를 끼움(목록에 자기 포함)
    struct SwapRecord
    {
        Unit::SPtr unit;
        std::vector<Unit::SPtr> visibleUnits;
    };
    // 전제: unit 은 컨테이너(지연 파괴) 또는 이 틱에 더 지우지 않는 고스트 표가 붙든다
    struct CellRecord
    {
        const Unit* unit{};
        AoiGrid::MoveResult change;
    };
    std::vector<std::variant<LeaveRecord, EnterRecord, SwapRecord, CellRecord>> records;

    const auto flushRecords = [&]
    {
        for (const auto& record : records)
        {
            if (const auto* leave = std::get_if<LeaveRecord>(&record))
            {
                for (const auto& observer : leave->observers)
                {
                    addDisappear(*observer, leave->unitId);
                }
            }
            else if (const auto* enter = std::get_if<EnterRecord>(&record))
            {
                std::optional<Common::UnitAppearInfo> described;
                for (const auto& other : enter->others)
                {
                    addAppearOf(*other, *enter->unit, described);
                    addAppear(*enter->unit, *other);
                }
            }
            else if (const auto* swap = std::get_if<SwapRecord>(&record))
            {
                std::optional<Common::UnitAppearInfo> described;
                for (const auto& other : swap->visibleUnits)
                {
                    if (other->GetUnitId() != swap->unit->GetUnitId())
                    {
                        addAppear(*swap->unit, *other);
                        addAppearOf(*other, *swap->unit, described);
                    }
                }
            }
            else if (const auto* cell = std::get_if<CellRecord>(&record))
            {
                const auto& unit = *cell->unit;
                std::optional<Common::UnitAppearInfo> described;
                for (const auto& other : cell->change.lostUnits)
                {
                    addDisappear(*other, unit.GetUnitId());
                    addDisappear(unit, other->GetUnitId());
                }
                for (const auto& other : cell->change.gainedUnits)
                {
                    addAppearOf(*other, unit, described);
                    addAppear(unit, *other);
                }
                // Far 에서 Near 로: Far 동안 피격 통지를 안 받아 HP 등이 묵었으므로 출현 통지로 다시 준다.
                for (const auto& other : cell->change.promotedUnits)
                {
                    addAppearOf(*other, unit, described);
                    addAppear(unit, *other);
                }
            }
        }
        records.clear();
    };

    const auto leaveGrid = [&](auto& grid, const Common::UnitId unitId)
    {
        if (auto observers = grid->Leave(unitId); !observers.empty())
        {
            records.emplace_back(LeaveRecord{unitId, std::move(observers)});
        }
    };
    const auto enterGrid = [&](auto& grid, const Unit::SPtr& unit, const Common::Position position)
    {
        if (auto others = grid->Enter(unit, position.x, position.y); !others.empty())
        {
            records.emplace_back(EnterRecord{unit, std::move(others)});
        }
    };
    // 격자와 고스트 표에서 같이 뺀다(표에서만 지우면 격자에만 남는 유령이 생긴다). shouldErase 는 남길 것의 표시를 바꿔도 된다.
    const auto eraseGhostsIf = [&](auto& grid, auto&& shouldErase)
    {
        for (auto it = _ghosts.begin(); it != _ghosts.end();)
        {
            if (!shouldErase(it->first, it->second))
            {
                ++it;
                continue;
            }
            leaveGrid(grid, it->first);
            it = _ghosts.erase(it);
        }
    };

    // 격자 잠금을 놓은 뒤(받는 사람을 다시 읽는다), 출현 통지 뒤에 보낸다.
    std::vector<Common::GhostEvent> ghostEvents;

    // 격자 칸이 지금 위치와 다를 수 있는데 이동 표시가 없는 유닛(Replace 로 끼운 것): 아래 위치 갱신이 표시와 상관없이
    // 한 번 맞춘다. 재현: GhostTest SwappedInPlayerTakesItsOwnCellOnTheSameTick,
    // PlayerLeavingRightAfterAMoveBecomesAGhostAtTheMovedCell
    std::vector<Unit::SPtr> realignEnteredUnits;
    std::vector<GhostUnit::SPtr> realignGhosts;

    {
        // 격자 쓰기 잠금을 변수로 쥔다(두 객체): 격자 변경과 고스트 표를 한 묶음으로 맞춰, 격자를 읽는 레인이
        // 반쯤 고친 격자를 보지 않게. 안에서 유닛 이동 칸을 잡는 것은 정한 순서(격자 -> 유닛 이동 모델)다. 통지는 놓은 뒤 보낸다.
        assert(!_unitsTicking.load() && "병렬 유닛 틱 중 격자 쓰기(AoiGrid 맨 위 전제)");
        auto aoi = _aoi.WLock();

        // 이번 틱에 남기기 시작한 것이 깎이지 않게 맨 앞에서 센다.
        eraseGhostsIf(aoi, [](const Common::UnitId /*unitId*/, GhostEntry& entry)
        {
            return entry.lingerTicks != 0 && --entry.lingerTicks == 0;
        });

        for (const auto& unit : changes.removedUnits)
        {
            // 존 이동으로 떠난 사람은 고스트로 바꿔 끼워 사라짐 없이 옆 존 조각이 이어받을 때까지 남긴다. 판단은 World 퇴장 지시의
            // 이유(W2ZLeaveZone)로 한다: 경계 너머 이동은 틱이 취소해 위치가 존 안에 남아 좌표로는 접속 종료와 못 가린다.
            if (_isGhostEnabled && unit->IsPlayer() && unit->HasLeftByHandoff())
            {
                auto ghost = std::make_shared<GhostUnit>(unit->Describe());
                aoi->Replace(ghost);
                realignGhosts.push_back(ghost);
                _ghosts[unit->GetUnitId()] = GhostEntry{std::move(ghost), Common::ZoneId{}, kGhostLingerTicks, false};
                continue;
            }
            leaveGrid(aoi, unit->GetUnitId());
        }

        for (const auto& unit : changes.enteredUnits)
        {
            // 고스트로 보이던 사람이 들어왔으면 그 자리에 진짜를 끼워 보던 사람이 계속 본다. 그래도 출현 통지는 양쪽에 보낸다:
            // 들어온 사람은 시야를 다시 받아야 하고, 보던 사람의 고스트 값(위치·HP)은 마지막 조각 값이다(HP 는 존을 옮기면 다시 찬다).
            if (const auto ghost = _ghosts.find(unit->GetUnitId()); ghost != _ghosts.end())
            {
                _ghosts.erase(ghost);
                aoi->Replace(unit);
                records.emplace_back(SwapRecord{unit, aoi->Visible(unit->GetUnitId())});
                realignEnteredUnits.push_back(unit);
                continue;
            }
            enterGrid(aoi, unit, unit->GetPosition());
        }
    }

    // 조각을 반영하기 전에 넣는다: 들어온 사람이 받는 고스트 출현은 지난 조각 값이다(그 뒤 같은 틱 이동 통지가 새 위치를 준다).
    flushRecords();

    {
        // 위와 같은 이유로 변수로 쥔다. 두 단계 사이에 읽는 레인은 입·퇴장만 반영된 격자를 본다(위치는 지난 틱 값).
        auto aoi = _aoi.WLock();

        // 상태가 먼저고 통지는 그 뒤다(같은 조각의 통지가 방금 들어온 고스트를 가리킬 수 있다).
        for (const auto& sync : std::exchange(_pendingGhostSyncs, {}))
        {
            auto& seen = _ghostSeens[sync.zoneId];
            if (seen.tickSeq != sync.tickSeq)
            {
                seen = GhostSeen{sync.tickSeq, _tickCount, {}};
            }
            seen.lastTick = _tickCount;

            for (const auto& state : sync.units)
            {
                const auto unitId = state.unit.unitId;
                seen.unitIds.insert(unitId);

                if (const auto found = _ghosts.find(unitId); found != _ghosts.end())
                {
                    auto& entry = found->second;
                    // 존 이동 중인 사람은 떠나는 존과 들어간 존 양쪽 조각에 다 실린다. 들어간 존 것이 진짜다.
                    if (state.handingOff && entry.source.IsValid() && entry.source != sync.zoneId
                        && entry.lingerTicks == 0)
                    {
                        continue;
                    }
                    entry.source = sync.zoneId;
                    entry.lingerTicks = 0;
                    entry.isHandingOff = state.handingOff;
                    entry.unit->SetState(state.unit);

                    entry.unit->Get<MoveComponent>().WLock()->TeleportIfChanged(state.unit.position.x,
                                                                                state.unit.position.y);
                    continue;
                }

                // 존 이동으로 막 들어온 사람이 떠난 존 조각에도 아직 실려 있다.
                if (aoi->Contains(unitId))
                {
                    continue;
                }

                auto ghost = std::make_shared<GhostUnit>(state.unit);
                enterGrid(aoi, ghost, state.unit.position);
                _ghosts.emplace(unitId, GhostEntry{std::move(ghost), sync.zoneId, 0, state.handingOff});
            }

            ghostEvents.insert(ghostEvents.end(), sync.events.begin(), sync.events.end());

            if (!sync.last)
            {
                continue;
            }

            // 이번 틱 조각에 없는 것은 띠를 떠났다. 존 이동 중이던 것만 잠깐 남긴다.
            eraseGhostsIf(aoi, [&](const Common::UnitId unitId, GhostEntry& entry) {
                if (entry.source != sync.zoneId || entry.lingerTicks != 0 || seen.unitIds.contains(unitId))
                {
                    return false;
                }
                if (entry.isHandingOff)
                {
                    entry.lingerTicks = kGhostLingerTicks;
                    return false;
                }
                return true;
            });
            seen.unitIds.clear();
        }

        // 상태 기반이라 "없음"은 다음 조각이 말해 주는데, 링크가 끊기거나 그 존이 고스트를 끄면 다음 조각이 영영 안 온다.
        for (auto seenIt = _ghostSeens.begin(); seenIt != _ghostSeens.end();)
        {
            if (_tickCount - seenIt->second.lastTick < kGhostStaleTicks)
            {
                ++seenIt;
                continue;
            }
            const auto source = seenIt->first;
            eraseGhostsIf(aoi, [source](const Common::UnitId /*unitId*/, const GhostEntry& entry) {
                return entry.source == source && entry.lingerTicks == 0;
            });
            seenIt = _ghostSeens.erase(seenIt);
        }

        // 잠금 순서는 격자 -> 유닛 이동 모델(AoiGrid 주석)이다.
        const auto updatePosition = [&](Unit& unit, const bool isForced = false)
        {
            // 서 있는 유닛(룻·쉬는 몬스터 포함)은 격자도 이동 알림도 바뀔 것이 없다.
            if (!isForced && !unit.HasMoveMark())
            {
                return;
            }
            const auto [position, hasMoved, hasFarMoved] = unit.Get<MoveComponent>().WLock()->TakeMovedState(isFarTick);

            auto cellChange = aoi->Move(unit.GetUnitId(), position.x, position.y);
            const auto newCell = cellChange ? std::optional{cellChange->to} : std::nullopt;
            if (cellChange)
            {
                if (unit.IsPlayer())
                {
                    cellChanges.insert_or_assign(unit.GetUnitId(), CellChange{cellChange->from, movers.size()});
                }
                if (!cellChange->lostUnits.empty() || !cellChange->gainedUnits.empty()
                    || !cellChange->promotedUnits.empty())
                {
                    records.emplace_back(CellRecord{&unit, std::move(*cellChange)});
                }
            }

            // 입력이 몇 번 왔든 Near 에는 틱마다 한 줄, Far 에는 Far 틱에만 마지막 위치 한 줄.
            if (hasMoved || hasFarMoved)
            {
                // 고스트는 이 존 유닛이 아니라 세지 않는다.
                const bool isCounted = shouldCountMoves && unit.GetType() != Unit::EType::Ghost;
                if (isCounted)
                {
                    ++moveCounts.units;
                    moveCounts.players += unit.IsPlayer() ? 1 : 0;
                }
                const auto cell = newCell ? newCell : aoi->FindCell(unit.GetUnitId());
                if (cell)
                {
                    movers.push_back(Mover{Common::UnitMove{unit.GetUnitId(), position}, *cell, hasMoved, hasFarMoved,
                                           isCounted, unit.IsPlayer()});
                }
            }
        };

        _unitContainer.ForEachReadied(updatePosition);
        // 고스트 이동보다 먼저 맞춘다: 들어온 사람이 받는 고스트 이동은 새 칸 기준이어야 방금 사라진 고스트의 이동을 받지 않는다.
        // 위에서 이미 맞췄으면 칸 변화가 없어 아무것도 더하지 않는다.
        for (const auto& unit : realignEnteredUnits)
        {
            updatePosition(*unit, true);
        }
        // 떠나며 만든 고스트는 표에 남은 그 객체일 때만 맞춘다: 같은 틱에 빠졌거나 같은 id 가 다시 끼워졌으면 격자의 그 id 는 다른 객체다.
        for (const auto& [unitId, entry] : _ghosts)
        {
            updatePosition(*entry.unit, std::ranges::contains(realignGhosts, entry.unit));
        }
    }

    flushRecords();

    {
        // 읽기 잠금을 변수로 쥔다: 칸마다 받는 사람과 칸 번호·시야 칸을 여러 번 읽는다. 격자를 쓰는 것은 이 스레드뿐이라
        // 위 쓰기 잠금을 놓은 사이에 바뀌지 않고, 그동안 다른 레인의 읽기는 막지 않는다.
        const auto aoi = _aoi.RLock();

        // 받는 사람을 칸마다 모은다(칸을 옮긴 사람은 따로).
        std::vector<int32_t> cellGroups(aoi->CellCount(), -1);
        aoi->ForEachOccupiedCell([&](const AoiGrid::Cell cell, const std::span<const Unit::SPtr> units)
        {
            for (const auto& unit : units)
            {
                const auto route = receiverOf(*unit);
                if (!route)
                {
                    continue;
                }
                if (const auto change = cellChanges.find(unit->GetUnitId()); change != cellChanges.end())
                {
                    movedReceivers.push_back(
                        MovedReceiver{*route, change->second.from, cell, change->second.firstMoverAtNewCell, {}});
                    continue;
                }
                auto& group = cellGroups[aoi->IndexOf(cell)];
                if (group < 0)
                {
                    group = static_cast<int32_t>(moveGroups.size());
                    moveGroups.emplace_back();
                }
                moveGroups[static_cast<size_t>(group)].routes.push_back(*route);
            }
        });

        // 입력이 몇 번 왔든 Near 에는 틱마다 한 줄, Far 에는 Far 틱에만 마지막 위치 한 줄.
        const auto addRecipients = [&](const Mover& mover, const size_t count)
        {
            if (mover.isCounted)
            {
                moveCounts.recipients += count;
                moveCounts.playerRecipients += mover.isPlayer ? count : 0;
            }
        };
        for (size_t index = 0; index < movers.size(); ++index)
        {
            const auto& mover = movers[index];
            aoi->ForEachCellInView(mover.cell, [&](const AoiGrid::Cell cell, const AoiGrid::ERange range)
            {
                const auto group = cellGroups[aoi->IndexOf(cell)];
                if (group < 0 || !(range == AoiGrid::ERange::Near ? mover.hasMoved : mover.hasFarMoved))
                {
                    return;
                }
                auto& target = moveGroups[static_cast<size_t>(group)];
                target.moves.push_back(mover.entry);
                addRecipients(mover, target.routes.size());
            });
            for (auto& receiver : movedReceivers)
            {
                const auto range = AoiGrid::RangeBetween(
                    mover.cell, index < receiver.firstMoverAtNewCell ? receiver.from : receiver.to);
                if (range && (*range == AoiGrid::ERange::Near ? mover.hasMoved : mover.hasFarMoved))
                {
                    receiver.moves.push_back(mover.entry);
                    addRecipients(mover, 1);
                }
            }
        }
    }
    if (shouldCountMoves)
    {
        _perf.AddMoves(moveCounts);
    }

    for (auto& [sessionId, batch] : batches)
    {
        FanoutChunked<Common::Z2CUnitDisappear>(batch.route, batch.disappearedIds);
        FanoutChunked<Common::Z2CUnitAppear>(batch.route, batch.appearedInfos);
    }
    for (const auto& group : moveGroups)
    {
        FanoutChunked<Common::Z2CMoveNotify>(group.routes, group.moves);
    }
    for (const auto& receiver : movedReceivers)
    {
        FanoutChunked<Common::Z2CMoveNotify>(receiver.route, receiver.moves);
    }

    for (auto& event : ghostEvents)
    {
        const auto packetId = static_cast<PacketId>(event.innerPacketId);
        const auto notify = ReadGhostNotify(packetId, event.payload);
        if (!notify || notify->subject != event.subject)
        {
            // 클라이언트에도 넘기지 않는다: 본문 id 가 subject 와 다르면 클라이언트는 이 존의 다른 유닛을 고친다.
            // 이벤트마다 로그를 남기면 링크가 계속 깨질 때 넘치므로 세어 10초 경계 타격 줄(UnreadableNotify)에 남긴다.
            ++_unreadableGhostNotifies;
            continue;
        }
        if (!_ghosts.contains(event.subject))
        {
            continue;
        }
        auto sessions = event.visibleRange ? SessionsVisible(event.subject) : SessionsNear(event.subject);
        // NotifyAttack 과 같은 규칙: 이 존 공격자는 고스트 둘레 밖으로 물러났어도 받는다.
        if (notify->attacker)
        {
            AddAttackerSession(sessions, *notify->attacker);
        }
        FanoutTo(std::move(sessions), packetId, std::move(event.payload));
    }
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
            Common::SendPacket(worldSession, chunk);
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

bool Zone::Handle(const Common::PlayerId playerId, const PacketId packetId,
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
