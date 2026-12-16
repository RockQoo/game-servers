#include "pch.h"
#include "Zone/Zone.h"

#include "Server/Common/Gen/Bot.h"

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

    // 더 긴 본문은 TryFromBytes 규칙대로 통과한다(뒤에 붙은 것은 이 빌드가 모르는 새 필드일 수 있다).
    [[nodiscard]] std::optional<GhostNotifyView> ReadGhostNotify(const PacketId packetId,
                                                                 const std::span<const byte> payloadBytes)
    {
        std::optional<GhostNotifyView> view;
        Common::GhostNotifies::ForEach([&]<typename TPacket>(std::type_identity<TPacket>)
        {
            if (TPacket packet{};
                packetId == TPacket::kPacketId && Common::TryFromBytes(packet, payloadBytes) && HasKnownValues(packet))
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

struct Zone::AoiUpdate
{
    // 사라짐 -> 출현 -> 이동 순으로 보낸다: 처음 보는 유닛의 이동이 출현보다 먼저 가면 받는 쪽이 버린다.
    // 같은 틱에 출현 -> 사라짐이면 사라짐을 넣을 때 앞의 출현을 지워 마지막 상태(안 보임)가 남게 한다.
    struct Batch
    {
        std::vector<Common::UnitId> disappearedIds;
        std::vector<Common::UnitAppearInfo> appearedInfos;
        ClientRoute route;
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

    Zone& zone;
    const bool isFarTick;
    const bool shouldCountMoves;
    std::unordered_map<Core::SessionId, Batch> batches;
    ZonePerf::MoveCounts moveCounts;
    std::vector<Mover> movers;
    std::unordered_map<Common::UnitId, CellChange> cellChanges;
    std::vector<MoveGroup> moveGroups;
    std::vector<MovedReceiver> movedReceivers;
    std::vector<std::variant<LeaveRecord, EnterRecord, SwapRecord, CellRecord>> records;

    // 격자 잠금을 놓은 뒤(받는 사람을 다시 읽는다), 출현 통지 뒤에 보낸다.
    std::vector<Common::GhostEvent> ghostEvents;

    // 격자 칸이 지금 위치와 다를 수 있는데 이동 표시가 없는 유닛(TryReplace 로 끼운 것): 아래 위치 갱신이 표시와 상관없이
    // 한 번 맞춘다. 재현: GhostTest SwappedInPlayerTakesItsOwnCellOnTheSameTick,
    // PlayerLeavingRightAfterAMoveBecomesAGhostAtTheMovedCell
    std::vector<Unit::SPtr> realignEnteredUnits;
    std::vector<GhostUnit::SPtr> realignGhosts;

    void ChangeGrid(const UnitContainer::TickChanges& changes);
    void SyncGhostsAndMove();
    void CollectMoveNotifies();
    void Send();
    void FlushRecords();

    Batch& BatchOf(const ClientRoute route);
    static std::optional<ClientRoute> ReceiverOf(const Unit& observer);
    void AddAppear(const Unit& observer, const Unit& subject);
    void AddAppearOf(const Unit& observer, const Unit& subject, std::optional<Common::UnitAppearInfo>& described);
    void AddDisappear(const Unit& observer, const Common::UnitId subjectId);
    void LeaveGrid(AoiGrid::RwLocked::WriteLock& grid, const Common::UnitId unitId);
    void EnterGrid(AoiGrid::RwLocked::WriteLock& grid, const Unit::SPtr& unit, const Common::Position position);
    void EraseGhostsIf(AoiGrid::RwLocked::WriteLock& grid, auto&& shouldErase);
    void ApplyGhostSyncs(AoiGrid::RwLocked::WriteLock& aoi);
    void EraseStaleGhosts(AoiGrid::RwLocked::WriteLock& aoi);
    void UpdatePositions(AoiGrid::RwLocked::WriteLock& aoi);
    void UpdatePosition(AoiGrid::RwLocked::WriteLock& aoi, Unit& unit, const bool isForced = false);
    void AddRecipients(const Mover& mover, const size_t count);
    void SendGhostEvents();
};

void Zone::UpdateAoi(const UnitContainer::TickChanges& changes)
{
    AoiUpdate update{.zone = *this, .isFarTick = _tickCount % _farMoveTicks == 0,
                     .shouldCountMoves = _perf.IsEnabled()};
    update.ChangeGrid(changes);

    // 조각을 반영하기 전에 넣는다: 들어온 사람이 받는 고스트 출현은 지난 조각 값이다(그 뒤 같은 틱 이동 통지가 새 위치를 준다).
    update.FlushRecords();

    update.SyncGhostsAndMove();

    update.FlushRecords();

    update.CollectMoveNotifies();
    if (update.shouldCountMoves)
    {
        _perf.AddMoves(update.moveCounts);
    }

    update.Send();
}

Zone::AoiUpdate::Batch& Zone::AoiUpdate::BatchOf(const ClientRoute route)
{
    auto& batch = batches[route.clientSessionId];
    batch.route = route;
    return batch;
}

// 존 이동 중인 사람은 새 존이 시야를 다시 채우므로 받지 않는다.
std::optional<ClientRoute> Zone::AoiUpdate::ReceiverOf(const Unit& observer)
{
    if (!observer.IsPlayer() || observer.IsCrossingZone())
    {
        return std::nullopt;
    }
    return observer.GetClientRoute();
}

void Zone::AoiUpdate::AddAppear(const Unit& observer, const Unit& subject)
{
    if (const auto session = ReceiverOf(observer))
    {
        BatchOf(*session).appearedInfos.push_back(subject.Describe());
    }
}

// 한 유닛을 여러 사람에게 보일 때(들어온 쪽)는 처음 필요할 때 한 번만 읽는다: Describe 는 유닛 칸 잠금을 두 번 잡는다.
void Zone::AoiUpdate::AddAppearOf(const Unit& observer, const Unit& subject,
                                  std::optional<Common::UnitAppearInfo>& described)
{
    if (const auto session = ReceiverOf(observer))
    {
        if (!described)
        {
            described = subject.Describe();
        }
        BatchOf(*session).appearedInfos.push_back(*described);
    }
}

void Zone::AoiUpdate::AddDisappear(const Unit& observer, const Common::UnitId subjectId)
{
    if (const auto session = ReceiverOf(observer))
    {
        auto& batch = BatchOf(*session);
        std::erase_if(batch.appearedInfos, [subjectId](const auto& info) { return info.unitId == subjectId; });
        batch.disappearedIds.push_back(subjectId);
    }
}

void Zone::AoiUpdate::FlushRecords()
{
    for (const auto& record : records)
    {
        if (const auto* leave = std::get_if<LeaveRecord>(&record))
        {
            for (const auto& observer : leave->observers)
            {
                AddDisappear(*observer, leave->unitId);
            }
        }
        else if (const auto* enter = std::get_if<EnterRecord>(&record))
        {
            std::optional<Common::UnitAppearInfo> described;
            for (const auto& other : enter->others)
            {
                AddAppearOf(*other, *enter->unit, described);
                AddAppear(*enter->unit, *other);
            }
        }
        else if (const auto* swap = std::get_if<SwapRecord>(&record))
        {
            std::optional<Common::UnitAppearInfo> described;
            for (const auto& other : swap->visibleUnits)
            {
                if (other->GetUnitId() != swap->unit->GetUnitId())
                {
                    AddAppear(*swap->unit, *other);
                    AddAppearOf(*other, *swap->unit, described);
                }
            }
        }
        else if (const auto* cell = std::get_if<CellRecord>(&record))
        {
            const auto& unit = *cell->unit;
            std::optional<Common::UnitAppearInfo> described;
            for (const auto& other : cell->change.lostUnits)
            {
                AddDisappear(*other, unit.GetUnitId());
                AddDisappear(unit, other->GetUnitId());
            }
            for (const auto& other : cell->change.gainedUnits)
            {
                AddAppearOf(*other, unit, described);
                AddAppear(unit, *other);
            }
            // Far 에서 Near 로: Far 동안 피격 통지를 안 받아 HP 등이 묵었으므로 출현 통지로 다시 준다.
            for (const auto& other : cell->change.promotedUnits)
            {
                AddAppearOf(*other, unit, described);
                AddAppear(unit, *other);
            }
        }
    }
    records.clear();
}

void Zone::AoiUpdate::LeaveGrid(AoiGrid::RwLocked::WriteLock& grid, const Common::UnitId unitId)
{
    if (auto observers = grid->Leave(unitId); !observers.empty())
    {
        records.emplace_back(LeaveRecord{unitId, std::move(observers)});
    }
}

void Zone::AoiUpdate::EnterGrid(AoiGrid::RwLocked::WriteLock& grid, const Unit::SPtr& unit,
                                const Common::Position position)
{
    if (auto others = grid->Enter(unit, position.x, position.y); !others.empty())
    {
        records.emplace_back(EnterRecord{unit, std::move(others)});
    }
}

// 격자와 고스트 표에서 같이 뺀다(표에서만 지우면 격자에만 남는 유령이 생긴다). shouldErase 는 남길 것의 표시를 바꿔도 된다.
void Zone::AoiUpdate::EraseGhostsIf(AoiGrid::RwLocked::WriteLock& grid, auto&& shouldErase)
{
    for (auto it = zone._ghosts.begin(); it != zone._ghosts.end();)
    {
        if (!shouldErase(it->first, it->second))
        {
            ++it;
            continue;
        }
        LeaveGrid(grid, it->first);
        it = zone._ghosts.erase(it);
    }
}

void Zone::AoiUpdate::ChangeGrid(const UnitContainer::TickChanges& changes)
{
    // 격자 쓰기 잠금을 변수로 쥔다(두 객체): 격자 변경과 고스트 표를 한 묶음으로 맞춰, 격자를 읽는 레인이
    // 반쯤 고친 격자를 보지 않게. 안에서 유닛 이동 칸을 잡는 것은 정한 순서(격자 -> 유닛 이동 모델)다. 통지는 놓은 뒤 보낸다.
    assert(!zone._unitsTicking.load() && "병렬 유닛 틱 중 격자 쓰기(AoiGrid 맨 위 전제)");
    auto aoi = zone._aoi.WLock();

    // 이번 틱에 남기기 시작한 것이 깎이지 않게 맨 앞에서 센다.
    EraseGhostsIf(aoi, [](const Common::UnitId /*unitId*/, GhostEntry& entry)
    {
        return entry.lingerTicks != 0 && --entry.lingerTicks == 0;
    });

    for (const auto& unit : changes.removedUnits)
    {
        // 존 이동으로 떠난 사람은 고스트로 바꿔 끼워 사라짐 없이 옆 존 조각이 이어받을 때까지 남긴다. 판단은 World 퇴장 지시의
        // 이유(W2ZLeaveZone)로 한다: 경계 너머 이동은 틱이 취소해 위치가 존 안에 남아 좌표로는 접속 종료와 못 가린다.
        if (zone._isGhostEnabled && unit->IsPlayer() && unit->HasLeftByHandoff())
        {
            auto ghost = std::make_shared<GhostUnit>(unit->Describe());
            aoi->TryReplace(ghost);
            realignGhosts.push_back(ghost);
            zone._ghosts[unit->GetUnitId()] = GhostEntry{std::move(ghost), Common::ZoneId{}, kGhostLingerTicks, false};
            continue;
        }
        LeaveGrid(aoi, unit->GetUnitId());
    }

    for (const auto& unit : changes.enteredUnits)
    {
        // 고스트로 보이던 사람이 들어왔으면 그 자리에 진짜를 끼워 보던 사람이 계속 본다. 그래도 출현 통지는 양쪽에 보낸다:
        // 들어온 사람은 시야를 다시 받아야 하고, 보던 사람의 고스트 값(위치·HP)은 마지막 조각 값이다(HP 는 존을 옮기면 다시 찬다).
        if (const auto ghost = zone._ghosts.find(unit->GetUnitId()); ghost != zone._ghosts.end())
        {
            zone._ghosts.erase(ghost);
            aoi->TryReplace(unit);
            records.emplace_back(SwapRecord{unit, aoi->Visible(unit->GetUnitId())});
            realignEnteredUnits.push_back(unit);
            continue;
        }
        EnterGrid(aoi, unit, unit->GetPosition());
    }
}

void Zone::AoiUpdate::SyncGhostsAndMove()
{
    // 위와 같은 이유로 변수로 쥔다. 두 단계 사이에 읽는 레인은 입·퇴장만 반영된 격자를 본다(위치는 지난 틱 값).
    auto aoi = zone._aoi.WLock();
    ApplyGhostSyncs(aoi);
    EraseStaleGhosts(aoi);
    UpdatePositions(aoi);
}

void Zone::AoiUpdate::ApplyGhostSyncs(AoiGrid::RwLocked::WriteLock& aoi)
{
    // 상태가 먼저고 통지는 그 뒤다(같은 조각의 통지가 방금 들어온 고스트를 가리킬 수 있다).
    for (const auto& sync : std::exchange(zone._pendingGhostSyncs, {}))
    {
        auto& seen = zone._ghostSeens[sync.zoneId];
        if (seen.tickSeq != sync.tickSeq)
        {
            seen = GhostSeen{sync.tickSeq, zone._tickCount, {}};
        }
        seen.lastTick = zone._tickCount;

        for (const auto& state : sync.units)
        {
            const auto unitId = state.unit.unitId;
            seen.unitIds.insert(unitId);

            if (const auto found = zone._ghosts.find(unitId); found != zone._ghosts.end())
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
            EnterGrid(aoi, ghost, state.unit.position);
            zone._ghosts.emplace(unitId, GhostEntry{std::move(ghost), sync.zoneId, 0, state.handingOff});
        }

        ghostEvents.insert(ghostEvents.end(), sync.events.begin(), sync.events.end());

        if (!sync.last)
        {
            continue;
        }

        // 이번 틱 조각에 없는 것은 띠를 떠났다. 존 이동 중이던 것만 잠깐 남긴다.
        EraseGhostsIf(aoi, [&](const Common::UnitId unitId, GhostEntry& entry) {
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
}

void Zone::AoiUpdate::EraseStaleGhosts(AoiGrid::RwLocked::WriteLock& aoi)
{
    // 상태 기반이라 "없음"은 다음 조각이 말해 주는데, 링크가 끊기거나 그 존이 고스트를 끄면 다음 조각이 영영 안 온다.
    for (auto seenIt = zone._ghostSeens.begin(); seenIt != zone._ghostSeens.end();)
    {
        if (zone._tickCount - seenIt->second.lastTick < kGhostStaleTicks)
        {
            ++seenIt;
            continue;
        }
        const auto source = seenIt->first;
        EraseGhostsIf(aoi, [source](const Common::UnitId /*unitId*/, const GhostEntry& entry) {
            return entry.source == source && entry.lingerTicks == 0;
        });
        seenIt = zone._ghostSeens.erase(seenIt);
    }
}

void Zone::AoiUpdate::UpdatePositions(AoiGrid::RwLocked::WriteLock& aoi)
{
    zone._unitContainer.ForEachReadied([&](Unit& unit) { UpdatePosition(aoi, unit); });
    // 고스트 이동보다 먼저 맞춘다: 들어온 사람이 받는 고스트 이동은 새 칸 기준이어야 방금 사라진 고스트의 이동을 받지 않는다.
    // 위에서 이미 맞췄으면 칸 변화가 없어 아무것도 더하지 않는다.
    for (const auto& unit : realignEnteredUnits)
    {
        UpdatePosition(aoi, *unit, true);
    }
    // 떠나며 만든 고스트는 표에 남은 그 객체일 때만 맞춘다: 같은 틱에 빠졌거나 같은 id 가 다시 끼워졌으면 격자의 그 id 는 다른 객체다.
    for (const auto& [unitId, entry] : zone._ghosts)
    {
        UpdatePosition(aoi, *entry.unit, std::ranges::contains(realignGhosts, entry.unit));
    }
}

// 잠금 순서는 격자 -> 유닛 이동 모델(AoiGrid 주석)이다.
void Zone::AoiUpdate::UpdatePosition(AoiGrid::RwLocked::WriteLock& aoi, Unit& unit, const bool isForced)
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
}

void Zone::AoiUpdate::CollectMoveNotifies()
{
    // 읽기 잠금을 변수로 쥔다: 칸마다 받는 사람과 칸 번호·시야 칸을 여러 번 읽는다. 격자를 쓰는 것은 이 스레드뿐이라
    // 위 쓰기 잠금을 놓은 사이에 바뀌지 않고, 그동안 다른 레인의 읽기는 막지 않는다.
    const auto aoi = zone._aoi.RLock();

    // 받는 사람을 칸마다 모은다(칸을 옮긴 사람은 따로).
    std::vector<int32_t> cellGroups(aoi->CellCount(), -1);
    aoi->ForEachOccupiedCell([&](const AoiGrid::Cell cell, const std::span<const Unit::SPtr> units)
    {
        for (const auto& unit : units)
        {
            const auto route = ReceiverOf(*unit);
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
            AddRecipients(mover, target.routes.size());
        });
        for (auto& receiver : movedReceivers)
        {
            const auto range = AoiGrid::RangeBetween(
                mover.cell, index < receiver.firstMoverAtNewCell ? receiver.from : receiver.to);
            if (range && (*range == AoiGrid::ERange::Near ? mover.hasMoved : mover.hasFarMoved))
            {
                receiver.moves.push_back(mover.entry);
                AddRecipients(mover, 1);
            }
        }
    }
}

// 입력이 몇 번 왔든 Near 에는 틱마다 한 줄, Far 에는 Far 틱에만 마지막 위치 한 줄.
void Zone::AoiUpdate::AddRecipients(const Mover& mover, const size_t count)
{
    if (mover.isCounted)
    {
        moveCounts.recipients += count;
        moveCounts.playerRecipients += mover.isPlayer ? count : 0;
    }
}

void Zone::AoiUpdate::Send()
{
    for (auto& [sessionId, batch] : batches)
    {
        zone.FanoutChunked<Common::Z2CUnitDisappear>(batch.route, batch.disappearedIds);
        zone.FanoutChunked<Common::Z2CUnitAppear>(batch.route, batch.appearedInfos);
    }
    for (const auto& group : moveGroups)
    {
        zone.FanoutChunked<Common::Z2CMoveNotify>(group.routes, group.moves);
    }
    for (const auto& receiver : movedReceivers)
    {
        zone.FanoutChunked<Common::Z2CMoveNotify>(receiver.route, receiver.moves);
    }

    SendGhostEvents();
}

void Zone::AoiUpdate::SendGhostEvents()
{
    for (auto& event : ghostEvents)
    {
        const auto packetId = static_cast<PacketId>(event.innerPacketId);
        const auto notify = ReadGhostNotify(packetId, event.payload);
        if (!notify || notify->subject != event.subject)
        {
            // 클라이언트에도 넘기지 않는다: 본문 id 가 subject 와 다르면 클라이언트는 이 존의 다른 유닛을 고친다.
            // 이벤트마다 로그를 남기면 링크가 계속 깨질 때 넘치므로 세어 10초 경계 타격 줄(UnreadableNotify)에 남긴다.
            ++zone._unreadableGhostNotifies;
            continue;
        }
        if (!zone._ghosts.contains(event.subject))
        {
            continue;
        }
        auto sessions = event.visibleRange ? zone.SessionsVisible(event.subject) : zone.SessionsNear(event.subject);
        // NotifyAttack 과 같은 규칙: 이 존 공격자는 고스트 둘레 밖으로 물러났어도 받는다.
        if (notify->attacker)
        {
            zone.AddAttackerSession(sessions, *notify->attacker);
        }
        zone.FanoutTo(std::move(sessions), packetId, std::move(event.payload));
    }
}
