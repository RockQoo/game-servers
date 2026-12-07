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

namespace
{
    [[nodiscard]] bool IsKnownSkillPhase(const Common::ESkillPhase phase) noexcept
    {
        switch (phase)
        {
        case Common::ESkillPhase::CastStart:
        case Common::ESkillPhase::CastCancel:
        case Common::ESkillPhase::Launch:
        case Common::ESkillPhase::EffectStart:
            return true;
        default:
            return false;
        }
    }

    // 고스트 통지 본문이 말하는 유닛(클라이언트가 고치는 대상)과 열거값 범위. 목록(Common::GhostNotifies)의 패킷마다 하나씩 둔다 --
    // 목록에 더하고 여기를 빠뜨리면 ReadGhostNotify 가 빌드되지 않는다.
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CAttackNotify& packet) noexcept { return packet.target; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CRespawnNotify& packet) noexcept { return packet.unitId; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CSkillNotify& packet) noexcept { return packet.caster; }
    [[nodiscard]] Common::UnitId SubjectOf(const Common::Z2CLevelUpNotify& packet) noexcept { return packet.unitId; }
    [[nodiscard]] bool HasKnownValues(const Common::Z2CAttackNotify& /*packet*/) noexcept { return true; }   // 열거 필드 없음
    [[nodiscard]] bool HasKnownValues(const Common::Z2CRespawnNotify& /*packet*/) noexcept { return true; }  // 열거 필드 없음
    [[nodiscard]] bool HasKnownValues(const Common::Z2CSkillNotify& packet) noexcept { return IsKnownSkillPhase(packet.phase); }
    [[nodiscard]] bool HasKnownValues(const Common::Z2CLevelUpNotify& /*packet*/) noexcept { return true; }  // 열거 필드 없음

    // 읽힌 고스트 통지에서 받는 쪽이 쓰는 값.
    struct GhostNotifyView
    {
        Common::UnitId subject;                  // 본문이 말하는 유닛. GhostEvent::subject 와 같아야 넘긴다
        std::optional<Common::UnitId> attacker;  // 공격 통지만: 때린 사람(이 존 사람이면 둘레 밖이어도 받는다)
    };

    // 옆 존이 보낸 고스트 통지가 받는 목록(Common::GhostNotifies)의 패킷이고, 그 형식으로 읽히고(모자란 바이트는 실패, 더 긴 것은
    // FromBytes 규칙대로 통과 -- 뒤에 붙은 것은 이 빌드가 모르는 새 필드일 수 있다), 열거값이 정의 안인가. 아니면 nullopt.
    [[nodiscard]] std::optional<GhostNotifyView> ReadGhostNotify(const PacketId packetId, const std::span<const byte> payload)
    {
        std::optional<GhostNotifyView> view;
        Common::GhostNotifies::ForEach([&]<typename TPacket>(std::type_identity<TPacket>)
        {
            if (TPacket packet{}; packetId == TPacket::kPacketId && Common::FromBytes(packet, payload) && HasKnownValues(packet))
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

// 격자를 띠만큼 넓힌다. 띠가 칸 크기의 배수라 존 안의 칸 경계는 넓히기 전과 같은 자리다.
static_assert(Common::kGhostBand == AoiGrid::kCellSize * AoiGrid::kViewRadius,
              "고스트 띠는 시야 5x5 의 반지름이다 -- 경계 칸에 선 사람이 보는 가장 먼 곳까지 옆 존을 복제한다");

// 경계 너머 대상까지(닿는 곳 + 고스트 여유 + 지연 여유) 축 거리가 한 칸 이하여야 판정 순간 공격자가 대상의 Near(3x3) 안에 서고,
// 범위 기술의 대상 찾기도 시전자 Near 만 보면 된다(Combat.h, CombatResolver::CollectAreaTargets). 여유가 한 번만 붙어야 성립한다:
// 원+대상의 조준 여유는 SkillArea::AimWithinRange 가 중심을 사거리 안으로 당겨 없애고, 직선 모서리는 둥글게 키운다(리뷰 R1·R3).
// 공격자 본인 통지는 이것과 별개로 NotifyAttack 이 따로 보낸다.
static_assert(Common::kMaxPlayerAttackRange + Common::kGhostRangeSlack + Common::kClientLagSlack <= AoiGrid::kCellSize,
              "플레이어 기술이 닿는 곳 상한 + 여유가 시야 한 칸을 넘으면 판정 순간 경계 너머 공격자가 대상의 Near 밖에 선다");

Zone::Zone(const ZoneDef& def, Core::SessionHolder& worldLink)
    : _def(def)
    , _worldLink(worldLink)
    , _aoi(def.xMin - Common::kGhostBand, def.xMax + Common::kGhostBand,
           def.yMin - Common::kGhostBand, def.yMax + Common::kGhostBand)
{
}

void Zone::Tick(const UnitTickContext& context)
{
    // 단계별 시간(부하 지표가 켜졌을 때만 잰다). 앞 표시부터 지금까지를 그 단계에 더한다.
    const bool timed = _perf.IsEnabled();
    auto mark = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const auto lap = [&](const ZonePerf::EPhase phase)
    {
        if (timed)
        {
            const auto now = std::chrono::steady_clock::now();
            _perf.AddPhase(phase, now - mark);
            mark = now;
        }
    };

    _unitContainer.Tick(context);
    lap(ZonePerf::EPhase::Units);

    // 옆 존 사람이 이 존 유닛(그쪽에선 고스트)에게 한 타격. 조각의 나머지(상태·통지)는 시야 갱신 때 반영하지만 타격은 지금
    // 꺼내 바로 아래 Resolve 에서 깎는다 -- 시야 갱신(Resolve 뒤)에서 넣으면 한 틱(50ms)을 더 기다린다.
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

    // 전투 2단계. 병렬 틱이 끝난 뒤 이 스레드 하나만 HP 를 깎는다. 이번 틱에 몬스터가 판정한 적중도 여기서 바로 들어간다.
    _combat.Resolve(context.now);
    lap(ZonePerf::EPhase::Resolve);

    // pack 의 부름을 넣는다. 다음 틱에 대상이 없는 몬스터는 이 대상을 쫓는다. Resolve 뒤라 같은 틱에 맞은 몬스터는
    // 이미 어그로가 있어 부름을 받지 않는다(때린 사람이 먼저).
    ApplyAssists();

    // 시체 치우기와 다시 세우기. 이번 틱에 죽은 몬스터는 아직 시체라 그대로 둔다.
    _spawner.Tick(context.now);

    // 시간이 지난 바닥 룻을 치운다. 이번 틱에 죽은 몬스터의 룻은 방금 떨어졌으므로 남는다.
    _loots.Tick(context.now);
    lap(ZonePerf::EPhase::Spawn);

    // 순회가 끝난 **뒤에** 확정한다 -- 이 줄이 위로 올라가면 병렬 순회 중에 대상 목록이
    // 바뀌고, 그 순간 raw 포인터가 매달린다.
    const auto changes = _unitContainer.OnEndTick();
    lap(ZonePerf::EPhase::EndTick);

    // 시야는 위치가 이번 틱 값으로 확정된 뒤에 맞춘다. 격자를 쓰는 곳은 여기 하나다.
    UpdateAoi(changes);
    lap(ZonePerf::EPhase::Aoi);

    // 시야가 이번 틱 값으로 맞은 뒤, 경계 띠의 상태를 옆 존으로 올린다.
    if (_ghostEnabled)
    {
        SendGhostSync();
    }
    lap(ZonePerf::EPhase::Ghost);
    if (timed)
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
    // 컨테이너가 편입·파괴 때 고쳐 둔 수를 옮기기만 한다(전 유닛 순회 없음, 3차 리뷰 C1-04). 그래서 매 틱 해도 틱 시간에 드러나지 않는다.
    _perf.StoreCounts(_unitContainer.GetReadiedCount(Unit::EType::Player), _unitContainer.GetReadiedCount(Unit::EType::Monster),
                      _unitContainer.GetReadiedCount(Unit::EType::Loot), static_cast<uint32_t>(_ghosts.size()));
}

void Zone::LogBoundaryHits()
{
    const auto outgoing = std::exchange(_outgoingStats, {});
    const auto incoming = _combat.TakeIncomingStats();
    const auto unreadable = std::exchange(_unreadableGhostNotifies, 0);
    if (outgoing.sent == 0 && outgoing.dropped == 0 && incoming.applied == 0 && incoming.dropped == 0 && unreadable == 0)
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
    const auto killLoots = std::exchange(_killLootOffered, 0);
    const auto killExps = std::exchange(_killExpOffered, 0);
    if (casts.started == 0 && casts.fired == 0 && casts.canceled == 0 && reflectKills == 0 && killLoots == 0 && killExps == 0)
    {
        return;
    }
    LOG.Info(ELogCategory::Zone, "시전")
        .KV("Zone", _def.zoneId).KV("Started", casts.started).KV("Fired", casts.fired).KV("Canceled", casts.canceled)
        .KV("ReflectKills", reflectKills).KV("KillLootOffered", killLoots).KV("KillExpOffered", killExps);
}

void Zone::OfferKillLoot(const Common::UnitId killer, const PendingHit::ERoute route, const bool byReflect,
                         std::vector<Common::UnitId>&& loots, const int32_t exp)
{
    // 룻은 설정을 따른다(끄면 바닥에 남긴다). 경험치는 설정과 상관없다 -- 둘 다 없으면 넘길 것이 없다.
    if (_killLootGrant == EKillLootGrant::Off || (_killLootGrant == EKillLootGrant::Reflect && !byReflect))
    {
        loots.clear();
    }
    if (loots.empty() && exp <= 0)
    {
        return;
    }
    // 경계 너머 처치자(옆 존이 판정해 보낸 타격)는 지갑·가방이 다른 존 프로세스에 있다. World 를 거쳐 넘기면 그 사이 존 이동·실패
    // 되돌리기 길이 새로 생기므로 지금처럼 바닥에 둔다(Docs/farming.html).
    if (route != PendingHit::ERoute::Local)
    {
        return;
    }
    const auto player = _unitContainer.FindPlayer(killer);
    if (!player)
    {
        return;   // 처치자가 몬스터이거나 이미 이 존을 떠났다
    }
    if (!loots.empty())
    {
        ++_killLootOffered;
    }
    if (exp > 0)
    {
        ++_killExpOffered;
    }
    _killLoots.push_back(KillLoot{.killer = player->GetPlayerId(), .killerObject = player, .loots = std::move(loots), .exp = exp});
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
    // 받는 사람마다 이번 틱의 사라짐·출현·이동을 한 통씩으로 모은다. 목록을 따로 들고 사라짐 -> 출현 -> 이동 순으로
    // 보낸다(처음 보는 유닛의 이동이 출현보다 먼저 가면 받는 쪽이 버린다). 같은 틱에 사라짐 -> 출현이면 그 순서
    // 그대로 맞고, 출현 -> 사라짐이면 사라짐을 넣을 때 앞의 출현을 지워 마지막 상태(안 보임)가 남게 한다.
    struct Batch
    {
        std::vector<Common::UnitId> disappeared;
        std::vector<Common::UnitAppearInfo> appeared;
        std::vector<Common::UnitMove> moves;
    };
    std::unordered_map<Core::SessionId, Batch> batches;
    const bool farTick = _tickCount % _farMoveTicks == 0;
    // 부하 지표: 켰을 때만 이동 수를 세어 넘긴다(12-07 4차 리뷰 C1-07 -- 꺼져 있으면 유닛 종류를 묻지 않는다). 남는 것은 받는 사람마다
    // 지역 변수 하나 더하기뿐이다(Docs/perf-metrics.html 5절).
    const bool countMoves = _perf.IsEnabled();
    ZonePerf::MoveCounts moveCounts;

    // 받는 쪽이 사람이고 존 이동 중이 아닐 때만 모은다(이동 중인 사람은 새 존이 시야를 다시 채운다).
    // 고스트는 사람이 아니므로(종류가 Ghost) 받지 않는다.
    const auto receiverOf = [](const Unit& observer) -> std::optional<Core::SessionId>
    {
        if (!observer.IsPlayer() || observer.IsCrossingZone())
        {
            return std::nullopt;
        }
        return observer.GetClientSessionId();
    };
    const auto addAppear = [&](const Unit& observer, const Unit& subject)
    {
        if (const auto session = receiverOf(observer))
        {
            batches[*session].appeared.push_back(subject.Describe());
        }
    };
    const auto addDisappear = [&](const Unit& observer, const Common::UnitId subjectId)
    {
        if (const auto session = receiverOf(observer))
        {
            auto& batch = batches[*session];
            std::erase_if(batch.appeared, [subjectId](const auto& info) { return info.unitId == subjectId; });
            batch.disappeared.push_back(subjectId);
        }
    };

    // 고스트에 대한 전투 통지. 격자 잠금을 놓은 뒤(통지 대상을 다시 읽는다), 출현 통지 뒤에 보낸다.
    std::vector<Common::GhostEvent> ghostEvents;

    {
        // **격자 쓰기 잠금을 변수로 쥔다(두 객체에 걸친 처리).** 격자의 나가기·들어오기·바꿔 끼우기와 이 존의 고스트 표
        // (_ghosts, TICK 전용)·받는 사람별 통을 한 묶음으로 맞춘다 -- 격자를 읽는 BASIC·병렬 틱이 고스트 표와 어긋난
        // 반쯤 고친 격자를 보면 안 된다. 그 안에서 유닛 이동 칸을 잡는 것은 정해 둔 순서(격자 -> 유닛 이동 모델,
        // AoiGrid.h)대로다. 통지는 잠금을 놓은 뒤 보낸다.
        auto aoi = _aoi.WLock();

        const auto leaveGrid = [&](const Common::UnitId unitId)
        {
            for (const auto& observer : aoi->Leave(unitId))
            {
                addDisappear(*observer, unitId);
            }
        };
        const auto enterGrid = [&](const Unit::SPtr& unit, const Common::Position position)
        {
            for (const auto& other : aoi->Enter(unit, position.x, position.y))
            {
                addAppear(*other, *unit);
                addAppear(*unit, *other);
            }
        };

        // 남겨 둔 고스트의 시간이 다 됐다. 아무 존도 이어받지 않았다. 이번 틱에 남기기 시작한 것이 깎이지 않게 맨 앞에서 센다.
        for (auto it = _ghosts.begin(); it != _ghosts.end();)
        {
            auto& entry = it->second;
            if (entry.lingerTicks == 0 || --entry.lingerTicks != 0)
            {
                ++it;
                continue;
            }
            leaveGrid(it->first);
            it = _ghosts.erase(it);
        }

        for (const auto& unit : changes.removed)
        {
            // **존 이동으로 떠난 사람은 고스트로 바꿔 끼운다.** 이유는 World 의 퇴장 지시가 정한다(W2ZLeaveZone) --
            // 경계 너머 이동은 틱이 취소해 위치가 존 안에 남으므로 좌표로는 접속 종료와 못 가린다.
            // 보던 사람에게 사라짐을 보내지 않고, 옆 존 조각이 이어받을 때까지 남긴다.
            if (_ghostEnabled && unit->IsPlayer() && unit->LeftByHandoff())
            {
                auto ghost = std::make_shared<GhostUnit>(unit->Describe());
                aoi->Replace(ghost);
                _ghosts[unit->GetUnitId()] = GhostEntry{std::move(ghost), Common::ZoneId{}, kGhostLingerTicks, false};
                continue;
            }
            leaveGrid(unit->GetUnitId());
        }

        for (const auto& unit : changes.entered)
        {
            // **고스트로 보이던 사람이 존 이동으로 들어왔다.** 자리에 진짜를 끼운다 -- 보던 사람은 계속 본다.
            // 들어온 사람 자신은 입장 통지를 받고 시야를 다시 받으므로 둘레 전원을 보낸다. 보던 사람에게는 사라짐 없이
            // 출현 통지로 진짜의 지금 상태를 준다(고스트의 위치·HP는 마지막 조각 값이고, HP는 존을 옮기면 다시 찬다).
            if (const auto ghost = _ghosts.find(unit->GetUnitId()); ghost != _ghosts.end())
            {
                _ghosts.erase(ghost);
                aoi->Replace(unit);
                for (const auto& other : aoi->Visible(unit->GetUnitId()))
                {
                    if (other->GetUnitId() != unit->GetUnitId())
                    {
                        addAppear(*unit, *other);
                        addAppear(*other, *unit);
                    }
                }
                continue;
            }
            enterGrid(unit, unit->GetPosition());
        }

        // 옆 존 조각을 도착 순서대로. 상태가 먼저고 통지는 그 뒤다(같은 조각의 통지가 방금 들어온 고스트를 가리킬 수 있다).
        for (const auto& sync : std::exchange(_pendingGhostSyncs, {}))
        {
            auto& seen = _ghostSeen[sync.zoneId];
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
                    if (state.handingOff && entry.source.IsValid() && entry.source != sync.zoneId && entry.lingerTicks == 0)
                    {
                        continue;
                    }
                    entry.source = sync.zoneId;
                    entry.lingerTicks = 0;
                    entry.handingOff = state.handingOff;
                    entry.unit->SetHp(state.unit.hp, state.unit.maxHp, state.unit.level);

                    entry.unit->Get<MoveComponent>().WLock()->TeleportIfChanged(state.unit.position.x, state.unit.position.y);
                    continue;
                }

                // 이 존의 진짜 유닛이다(존 이동으로 막 들어온 사람이 떠난 존 조각에도 아직 실려 있다).
                if (aoi->Contains(unitId))
                {
                    continue;
                }

                auto ghost = std::make_shared<GhostUnit>(state.unit);
                enterGrid(ghost, state.unit.position);
                _ghosts.emplace(unitId, GhostEntry{std::move(ghost), sync.zoneId, 0, state.handingOff});
            }

            ghostEvents.insert(ghostEvents.end(), sync.events.begin(), sync.events.end());

            if (!sync.last)
            {
                continue;
            }

            // 이 존이 보내던 고스트 중 이번 틱 조각에 없는 것은 띠를 떠났다. 존 이동 중이던 것만 잠깐 남긴다.
            for (auto it = _ghosts.begin(); it != _ghosts.end();)
            {
                auto& entry = it->second;
                if (entry.source != sync.zoneId || entry.lingerTicks != 0 || seen.unitIds.contains(it->first))
                {
                    ++it;
                    continue;
                }
                if (entry.handingOff)
                {
                    entry.lingerTicks = kGhostLingerTicks;
                    ++it;
                    continue;
                }
                leaveGrid(it->first);
                it = _ghosts.erase(it);
            }
            seen.unitIds.clear();
        }

        // **조각이 끊긴 원본의 고스트를 지운다.** 상태 기반이라 "없음"은 다음 조각이 말해 주는데, 링크가 끊기거나
        // 그 존이 고스트를 끄면 다음 조각이 영영 오지 않는다. 남겨 둔 고스트(lingerTicks)는 제 시간에 지워진다.
        for (auto seenIt = _ghostSeen.begin(); seenIt != _ghostSeen.end();)
        {
            if (_tickCount - seenIt->second.lastTick < kGhostStaleTicks)
            {
                ++seenIt;
                continue;
            }
            const auto source = seenIt->first;
            for (auto it = _ghosts.begin(); it != _ghosts.end();)
            {
                if (it->second.source != source || it->second.lingerTicks != 0)
                {
                    ++it;
                    continue;
                }
                leaveGrid(it->first);
                it = _ghosts.erase(it);
            }
            seenIt = _ghostSeen.erase(seenIt);
        }

        // 위치를 격자에 맞추고 이동을 알린다. 칸이 바뀐 유닛만 칸 변화 결과가 있다. 방금 들어온 유닛은 위에서 그 자리에
        // 넣었으므로 여기선 그대로다. 잠금 순서는 격자 -> 유닛 이동 모델(AoiGrid 주석)이다.
        const auto updatePosition = [&](Unit& unit)
        {
            const auto [position, moved, farMoved] = unit.Get<MoveComponent>().WLock()->TakeMovedState(farTick);

            if (const auto cellChange = aoi->Move(unit.GetUnitId(), position.x, position.y))
            {
                for (const auto& other : cellChange->lost)
                {
                    addDisappear(*other, unit.GetUnitId());
                    addDisappear(unit, other->GetUnitId());
                }
                for (const auto& other : cellChange->gained)
                {
                    addAppear(*other, unit);
                    addAppear(unit, *other);
                }
                // Far 에서 Near 로: 그동안 피격을 안 받아 HP 등이 묵었으므로 출현 통지로 지금 상태를 다시 준다.
                for (const auto& other : cellChange->promoted)
                {
                    addAppear(*other, unit);
                    addAppear(unit, *other);
                }
            }

            // 이번 틱에 위치가 확정된 유닛은 Near(자기 포함)에 한 줄씩 -- 입력이 몇 번 왔든 틱마다 한 번이다.
            // Far 에는 Far 틱에만, 그 사이에 움직였으면 마지막 위치 한 줄.
            if (moved || farMoved)
            {
                const Common::UnitMove entry{unit.GetUnitId(), position};
                uint64_t recipients = 0;
                aoi->ForEachVisible(unit.GetUnitId(), [&](const Unit& observer, const AoiGrid::ERange range)
                {
                    if (!(range == AoiGrid::ERange::Near ? moved : farMoved))
                    {
                        return;
                    }
                    if (const auto session = receiverOf(observer))
                    {
                        batches[*session].moves.push_back(entry);
                        ++recipients;
                    }
                });
                // 부하 지표: 이동 한 건이 몇 명에게 갔나(고스트는 이 존 유닛이 아니라 세지 않는다).
                if (countMoves && unit.GetType() != Unit::EType::Ghost)
                {
                    ++moveCounts.units;
                    moveCounts.recipients += recipients;
                    if (unit.IsPlayer())
                    {
                        ++moveCounts.players;
                        moveCounts.playerRecipients += recipients;
                    }
                }
            }
        };

        _unitContainer.ForEachReadied(updatePosition);
        for (const auto& [unitId, entry] : _ghosts)
        {
            updatePosition(*entry.unit);
        }
    }
    if (countMoves)
    {
        _perf.AddMoves(moveCounts);
    }

    for (auto& [session, batch] : batches)
    {
        for (const auto chunk : batch.disappeared | std::views::chunk(Common::Z2CUnitDisappear::kMaxUnits))
        {
            const Common::Z2CUnitDisappear packet{std::ranges::to<std::vector>(chunk)};
            FanoutTo({session}, Common::Z2CUnitDisappear::kPacketId, Common::ToBytes(packet));
        }
        for (const auto chunk : batch.appeared | std::views::chunk(Common::Z2CUnitAppear::kMaxUnits))
        {
            const Common::Z2CUnitAppear packet{std::ranges::to<std::vector>(chunk)};
            FanoutTo({session}, Common::Z2CUnitAppear::kPacketId, Common::ToBytes(packet));
        }
        for (const auto chunk : batch.moves | std::views::chunk(Common::Z2CMoveNotify::kMaxUnits))
        {
            const Common::Z2CMoveNotify packet{std::ranges::to<std::vector>(chunk)};
            FanoutTo({session}, Common::Z2CMoveNotify::kPacketId, Common::ToBytes(packet));
        }
    }

    // 고스트 둘레에 옆 존의 통지(Common::GhostNotifies: 공격·부활·시전/투사체·레벨 업)를 같은 범위로.
    for (auto& event : ghostEvents)
    {
        const auto packetId = static_cast<PacketId>(event.innerPacketId);
        const auto notify = ReadGhostNotify(packetId, event.payload);
        if (!notify || notify->subject != event.subject)
        {
            // 목록 밖 번호·서버가 읽지 못한 바이트·정의 밖 열거값·subject 와 다른 유닛을 말하는 본문은 클라이언트에도 넘기지 않고
            // 버린다(공격·부활·시전·레벨 업 모두, 리뷰 C1-03, 3차 C1-02·C1-03). 본문 id 가 다르면 클라이언트는 이 존의 다른 유닛을
            // 고친다. 이벤트마다 남기면 링크가 계속 깨질 때 로그가 넘치므로 세어 두고 10초마다 경계 타격 줄(UnreadableNotify)에 같이 남긴다.
            ++_unreadableGhostNotifies;
            continue;
        }
        if (!_ghosts.contains(event.subject))
        {
            continue;
        }
        auto sessions = event.visibleRange ? SessionsVisible(event.subject) : SessionsNear(event.subject);
        // 이 존 사람이 경계 너머를 때린 결과면 고스트 둘레 밖으로 물러났어도 본인에게 간다(NotifyAttack 과 같은 규칙).
        if (notify->attacker)
        {
            AddAttackerSession(sessions, *notify->attacker);
        }
        FanoutTo(std::move(sessions), packetId, std::move(event.payload));
    }
}

void Zone::NotifyAttack(const Common::Z2CAttackNotify& notify, const bool killed) const
{
    auto bytes = Common::ToBytes(notify);
    QueueGhostEvent<Common::Z2CAttackNotify>(notify.target, killed, bytes);
    auto sessions = killed ? SessionsVisible(notify.target) : SessionsNear(notify.target);
    AddAttackerSession(sessions, notify.attacker);
    FanoutTo(std::move(sessions), Common::Z2CAttackNotify::kPacketId, std::move(bytes));
}

void Zone::AddAttackerSession(std::vector<Core::SessionId>& sessions, const Common::UnitId attackerId) const
{
    const auto attacker = _unitContainer.FindUnit(attackerId);
    if (!attacker || !attacker->IsPlayer() || attacker->IsCrossingZone())
    {
        return;
    }
    if (const auto session = attacker->GetClientSessionId(); !std::ranges::contains(sessions, session))
    {
        sessions.push_back(session);
    }
}

void Zone::QueueGhostEventBytes(const Common::UnitId unitId, const bool visibleRange, const PacketId packetId,
                           const std::vector<byte>& payload) const
{
    if (!_ghostEnabled)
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

    std::scoped_lock lock(_ghostEventsMutex);
    _ghostEvents.push_back(Common::GhostEvent{
        .subject = unitId,
        .position = position,
        .visibleRange = visibleRange,
        .innerPacketId = static_cast<uint16_t>(packetId),
        .payload = payload,
    });
}

std::vector<Common::Z2WGhostSync> Zone::BuildGhostSync(const int64_t sentAtUs)
{
    // 경계 띠 안의 플레이어·몬스터 전부. 죽은 몬스터(시체)도 싣는다 -- 옆 존에서도 쓰러진 채로 보인다.
    std::vector<Common::GhostState> states;
    _unitContainer.ForEachReadied([&](const Unit& unit)
    {
        if (unit.GetType() != Unit::EType::Player && unit.GetType() != Unit::EType::Monster)
        {
            return;
        }
        auto info = unit.Describe();
        if (_ghostInner.Contains(info.position.x, info.position.y))
        {
            return;
        }
        states.push_back(Common::GhostState{std::move(info), unit.IsCrossingZone()});
    });

    std::vector<Common::GhostEvent> events;
    {
        std::scoped_lock lock(_ghostEventsMutex);
        events.swap(_ghostEvents);
    }

    // 고스트에게 한 타격을 그 고스트를 보내 주는 존으로. 고스트가 이미 없거나(띠를 떠남, 이 존으로 들어와 진짜가 됨) 아무 존도
    // 이어받지 않은 남겨 둔 고스트면 버린다 -- 대상이 존을 옮기는 중이다(결정 ③).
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

    // 띠가 비었어도 한 조각은 보낸다 -- 받는 존은 그 조각을 보고 띠를 떠난 고스트를 지운다.
    const auto chunkCount = std::max({size_t{1},
                                      (states.size() + Common::Z2WGhostSync::kMaxUnits - 1) / Common::Z2WGhostSync::kMaxUnits,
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
    [[nodiscard]] std::vector<Core::SessionId> ReceiversOf(const std::vector<Unit::SPtr>& units)
    {
        // 부하 지표(켰을 때만): 격자가 돌려준 주변 목록 하나(비었으면 할당이 없어 세지 않는다, 12-07 4차 리뷰 C1-05). 여기서 만든 받는 사람
        // 목록은 FanoutTo 로 move 되어 거기서 센다(12-07 3차 리뷰 C1-02 -- 같은 목록을 두 번 세지 않게).
        Core::CountAlloc(Core::EAllocSite::Fanout, units.capacity() > 0 ? 1 : 0);
        return units
            | std::views::filter([](const auto& unit) { return unit->IsPlayer() && !unit->IsCrossingZone(); })
            | std::views::transform([](const auto& unit) { return unit->GetClientSessionId(); })
            | std::ranges::to<std::vector>();
    }
}

std::vector<Core::SessionId> Zone::SessionsNear(const Common::UnitId unitId) const
{
    return ReceiversOf(_aoi->Near(unitId));
}

std::vector<Core::SessionId> Zone::SessionsVisible(const Common::UnitId unitId) const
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

    for (const auto chunk : units | std::views::chunk(Common::Z2CUnitAppear::kMaxUnits))
    {
        const Common::Z2CUnitAppear packet{std::ranges::to<std::vector>(chunk)};
        FanoutTo({viewer.GetClientSessionId()}, Common::Z2CUnitAppear::kPacketId, Common::ToBytes(packet));
    }
}

void Zone::SpawnMonsters(const std::span<const MonsterSpec* const> monsters)
{
    const auto count = static_cast<int32_t>(monsters.size());
    if (count == 0)
    {
        return;
    }

    // 존을 n x n 칸으로 나눠 칸 가운데에 차례로 선다. 존이 시야 칸보다 훨씬 커서 한곳에 모으면 대부분이 빈 땅이다.
    // 그 점이 든 **시야 칸의 가운데**로 옮긴다 -- 나눈 칸 가운데가 시야 칸 경계(25의 배수)에 떨어지면 화면의 격자로는
    // 어느 칸인지 알 수 없고, 경계 위에 서 있는데 안 보이는 몬스터가 생긴다.
    const auto perSide = static_cast<int32_t>(std::ceil(std::sqrt(static_cast<float>(count))));
    const float stepX = (_def.xMax - _def.xMin) / static_cast<float>(perSide);
    const float stepY = (_def.yMax - _def.yMin) / static_cast<float>(perSide);
    const auto toCellCenter = [](const float offset)
    {
        return (std::floor(offset / AoiGrid::kCellSize) + 0.5f) * AoiGrid::kCellSize;
    };
    for (const auto index : std::views::iota(0, count))
    {
        const Common::Position home{
            _def.xMin + toCellCenter((static_cast<float>(index % perSide) + 0.5f) * stepX),
            _def.yMin + toCellCenter((static_cast<float>(index / perSide) + 0.5f) * stepY)};
        // 순서는 SpawnTable::PostLoad 가 종류를 번갈아 섞어 둔 그대로다(ZoneSpawnList::monsters).
        _spawner.AddSlot(*monsters[static_cast<size_t>(index)], home);
    }

    LOG.Info(ELogCategory::Zone, "몬스터 배치").KV("Zone", _def.zoneId).KV("Count", count);
}

void Zone::SpawnMonsterAt(const MonsterSpec& spec, const Common::Position home, const std::optional<std::chrono::milliseconds> respawn)
{
    _spawner.AddSlot(spec, home, respawn);
    LOG.Info(ELogCategory::Zone, "몬스터 고정 배치")
        .KV("Zone", _def.zoneId).KV("Template", static_cast<int32_t>(spec.templateId)).KV("X", home.x).KV("Y", home.y)
        .KV("RespawnMs", respawn ? respawn->count() : -1);
}

void Zone::RequestAssist(const Common::UnitId helper, const Common::UnitId target)
{
    std::scoped_lock lock(_assistsMutex);
    _assists.emplace_back(helper, target);
}

void Zone::ApplyAssists()
{
    std::vector<std::pair<Common::UnitId, Common::UnitId>> taken;
    {
        std::scoped_lock lock(_assistsMutex);
        taken.swap(_assists);
    }
    for (const auto& [helper, target] : taken)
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
    std::scoped_lock lock(_crossingsMutex);
    _crossings.push_back(ZoneCrossing{unitId, x, y});
}

std::vector<ZoneCrossing> Zone::TakeCrossings()
{
    std::vector<ZoneCrossing> taken;

    std::scoped_lock lock(_crossingsMutex);
    taken.swap(_crossings);

    return taken;
}

bool Zone::Handle(const Common::PlayerId playerId, const PacketId packetId,
                  const std::span<const byte> payload)
{
    const auto player = _unitContainer.FindPlayer(Common::UnitId{playerId.Value()});
    if (!player)
    {
        return false;
    }

    player->Handle(*this, packetId, payload);
    return true;
}

void Zone::Fanout(const PacketId innerPacketId, std::vector<byte>&& payload,
                  const Core::SessionId excludeClientSessionId) const
{
    auto targets = _unitContainer.CollectClientSessionIds();
    std::erase(targets, excludeClientSessionId);
    FanoutTo(std::move(targets), innerPacketId, std::move(payload));
}

void Zone::FanoutTo(std::vector<Core::SessionId>&& targets, const PacketId innerPacketId,
                    std::vector<byte>&& payload) const
{
    // 부하 지표(켰을 때만): 대상 목록 하나 + 본문 하나(레인 메시지는 PushMsg 가 따로 센다). 대상 목록은 부른 쪽이 만들어 넘긴 것
    // (ReceiversOf·CollectClientSessionIds·{session})이고 여기서만 센다. 빈 vector 는 힙을 잡지 않으므로 실제로 잡힌 것(용량 > 0)만 센다 --
    // 시야 안에 사람이 없는 통지가 많은 존에서 할당 수가 부풀지 않게(12-07 4차 리뷰 C1-05, ZoneTests ZonePerfTest).
    Core::CountAlloc(Core::EAllocSite::Fanout, (targets.capacity() > 0 ? 1 : 0) + (payload.capacity() > 0 ? 1 : 0));
    if (_fanoutObserver)
    {
        _fanoutObserver(targets, innerPacketId, payload);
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
                   std::move(payload)});
}

void Zone::SendToClient(const Core::SessionId clientSessionId, const PacketId innerPacketId,
                        const std::span<const byte> payload) const
{
    const auto worldSession = _worldLink.Get();
    if (!worldSession)
    {
        return;
    }

    Common::SendRelay(worldSession, PacketId::Z2WRelay, clientSessionId, innerPacketId, payload);
}
