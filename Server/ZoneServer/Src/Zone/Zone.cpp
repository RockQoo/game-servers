#include "pch.h"
#include "Zone/Zone.h"

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Processor/ProcessorIds.h"
#include "Processor/ZoneMsg.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Core/Src/Base/RUID.h"

Zone::Zone(const ZoneDef& def, Core::SessionHolder& worldLink)
    : _def(def)
    , _worldLink(worldLink)
    , _aoi(def.xMin, def.xMax, def.yMin, def.yMax)
{
}

void Zone::Tick(const UnitTickContext& context)
{
    _unitContainer.Tick(context);

    // 전투 2단계. 병렬 틱이 끝난 뒤 이 스레드 하나만 HP 를 깎는다. 이번 틱에 몬스터가 판정한 적중도 여기서 바로 들어간다.
    _combat.Resolve(context.now);

    // 시체 치우기와 다시 세우기. 이번 틱에 죽은 몬스터는 아직 시체라 그대로 둔다.
    _spawner.Tick(context.now);

    // 시간이 지난 바닥 룻을 치운다. 이번 틱에 죽은 몬스터의 룻은 방금 떨어졌으므로 남는다.
    _loots.Tick(context.now);

    // 순회가 끝난 **뒤에** 확정한다 -- 이 줄이 위로 올라가면 병렬 순회 중에 대상 목록이
    // 바뀌고, 그 순간 raw 포인터가 매달린다.
    const auto changes = _unitContainer.OnEndTick();

    // 시야는 위치가 이번 틱 값으로 확정된 뒤에 맞춘다. 격자를 쓰는 곳은 여기 하나다.
    UpdateAoi(changes);
    ++_tickCount;
}

void Zone::UpdateAoi(const UnitContainer::TickChanges& changes)
{
    // 받는 사람마다 이번 틱의 사라짐·출현·이동을 한 통씩으로 모은다. 같은 틱에 나갔다 다시 들어온 유닛은
    // 사라짐이 먼저 나가야 하므로 목록을 따로 들고 사라짐 -> 출현 -> 이동 순으로 보낸다(처음 보는 유닛의 이동이
    // 출현보다 먼저 가면 받는 쪽이 버린다).
    struct Batch
    {
        std::vector<Common::UnitId> disappeared;
        std::vector<Common::UnitAppearInfo> appeared;
        std::vector<Common::UnitMove> moves;
    };
    std::unordered_map<Core::SessionId, Batch> batches;
    const bool farTick = _tickCount % _farMoveTicks == 0;

    // 받는 쪽이 사람이고 존 이동 중이 아닐 때만 모은다(이동 중인 사람은 새 존이 시야를 다시 채운다).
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
            batches[*session].disappeared.push_back(subjectId);
        }
    };

    {
        auto aoi = _aoi.WLock();

        for (const auto& unit : changes.removed)
        {
            for (const auto& observer : aoi->Leave(unit->GetUnitId()))
            {
                addDisappear(*observer, unit->GetUnitId());
            }
        }

        for (const auto& unit : changes.entered)
        {
            const auto position = unit->GetPosition();
            for (const auto& other : aoi->Enter(unit, position.x, position.y))
            {
                addAppear(*other, *unit);
                addAppear(*unit, *other);
            }
        }

        // 칸이 바뀐 유닛만 결과가 있다. 방금 들어온 유닛은 위에서 그 자리에 넣었으므로 여기선 그대로다.
        // 잠금 순서는 격자 -> 유닛 이동 모델(AoiGrid 주석)이다.
        _unitContainer.ForEachReadied([&](Unit& unit)
        {
            Common::Position position{};
            bool moved = false;
            bool farMoved = false;
            {
                auto move = unit.Get<MoveComponent>().WLock();
                position = Common::Position{move->GetX(), move->GetY()};
                moved = move->TakeMoved();
                farMoved = farTick && move->TakeMovedForFar();
            }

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
                aoi->ForEachVisible(unit.GetUnitId(), [&](const Unit& observer, const AoiGrid::ERange range)
                {
                    if (!(range == AoiGrid::ERange::Near ? moved : farMoved))
                    {
                        return;
                    }
                    if (const auto session = receiverOf(observer))
                    {
                        batches[*session].moves.push_back(entry);
                    }
                });
            }
        });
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
}

namespace
{
    [[nodiscard]] std::vector<Core::SessionId> ReceiversOf(const std::vector<Unit::SPtr>& units)
    {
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

void Zone::SpawnMonsters(const int32_t count)
{
    if (count <= 0)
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
        // 약·중·강을 번갈아 세운다.
        _spawner.AddSlot(static_cast<Common::EMonsterKind>(index % static_cast<int32_t>(Common::kMonsterKindCount)), home);
    }

    LOG.Info(ELogCategory::Zone, "몬스터 배치").KV("Zone", _def.zoneId).KV("Count", count);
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
