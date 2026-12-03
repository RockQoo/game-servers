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

    // 순회가 끝난 **뒤에** 확정한다 -- 이 줄이 위로 올라가면 병렬 순회 중에 대상 목록이
    // 바뀌고, 그 순간 raw 포인터가 매달린다.
    const auto changes = _unitContainer.OnEndTick();

    // 시야는 위치가 이번 틱 값으로 확정된 뒤에 맞춘다. 격자를 쓰는 곳은 여기 하나다.
    UpdateAoi(changes);
}

void Zone::UpdateAoi(const UnitContainer::TickChanges& changes)
{
    // 받는 사람마다 이번 틱의 사라짐·출현을 한 통씩으로 모은다. 같은 틱에 나갔다 다시 들어온 유닛은
    // 사라짐이 먼저 나가야 하므로 두 목록을 따로 들고 사라짐부터 보낸다.
    struct Batch
    {
        std::vector<Common::UnitId> disappeared;
        std::vector<Common::UnitAppearInfo> appeared;
    };
    std::unordered_map<Core::SessionId, Batch> batches;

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
        _unitContainer.ForEachReadied([&](Unit& unit)
        {
            const auto position = unit.GetPosition();
            const auto moved = aoi->Move(unit.GetUnitId(), position.x, position.y);
            if (!moved)
            {
                return;
            }
            for (const auto& other : moved->lost)
            {
                addDisappear(*other, unit.GetUnitId());
                addDisappear(unit, other->GetUnitId());
            }
            for (const auto& other : moved->gained)
            {
                addAppear(*other, unit);
                addAppear(unit, *other);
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
    }
}

std::vector<Core::SessionId> Zone::SessionsNear(const Common::UnitId unitId) const
{
    return _aoi->Near(unitId)
        | std::views::filter([](const auto& unit) { return unit->IsPlayer() && !unit->IsCrossingZone(); })
        | std::views::transform([](const auto& unit) { return unit->GetClientSessionId(); })
        | std::ranges::to<std::vector>();
}

void Zone::SendFullView(const Unit& viewer) const
{
    const auto viewerId = viewer.GetUnitId();
    const auto units = _aoi->Near(viewerId)
        | std::views::filter([viewerId](const auto& unit) { return unit->GetUnitId() != viewerId; })
        | std::views::transform([](const auto& unit) { return unit->Describe(); })
        | std::ranges::to<std::vector>();

    for (const auto chunk : units | std::views::chunk(Common::Z2CUnitAppear::kMaxUnits))
    {
        const Common::Z2CUnitAppear packet{std::ranges::to<std::vector>(chunk)};
        FanoutTo({viewer.GetClientSessionId()}, Common::Z2CUnitAppear::kPacketId, Common::ToBytes(packet));
    }
}

std::expected<Common::Z2CAttackNotify, Common::EAttackReject>
Zone::ResolveAttack(Unit& attacker, const Common::UnitId targetId, const Common::ESkill skill,
                    const Common::SkillSpec& spec, const CombatModel::Clock::time_point now)
{
    using enum Common::EAttackReject;

    if (attacker.Combat().IsDead())
    {
        return std::unexpected(AttackerDead);
    }

    const auto target = targetId == attacker.GetUnitId() ? nullptr : _unitContainer.FindUnit(targetId);
    if (!target)
    {
        return std::unexpected(NoTarget);
    }
    if (target->Combat().IsDead())
    {
        return std::unexpected(TargetDead);
    }

    const auto from = attacker.GetPosition();
    const auto to = target->GetPosition();
    if (std::hypot(to.x - from.x, to.y - from.y) > spec.range)
    {
        return std::unexpected(OutOfRange);
    }

    if (!attacker.Combat().TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
    {
        return std::unexpected(Cooldown);
    }

    // 판정과 피해 사이에 다른 공격이 먼저 죽였을 수 있다 -- CAS 가 그걸 가려 준다.
    const auto hit = target->Combat().TakeDamage(spec.damage, now);
    if (!hit)
    {
        return std::unexpected(TargetDead);
    }
    target->OnAttacked(attacker.GetUnitId());

    const Common::Z2CAttackNotify notify{attacker.GetUnitId(), targetId, skill, hit->damage, hit->hpAfter};
    NotifyNear(targetId, notify);

    if (hit->killed)
    {
        LOG.Info(ELogCategory::Zone, "유닛 사망")
            .KV("Zone", _def.zoneId).KV("Attacker", attacker.GetUnitId()).KV("Target", targetId)
            .KV("Skill", std::to_underlying(skill));
    }
    return notify;
}

void Zone::SpawnMonsters(const int32_t count)
{
    const float centerX = (_def.xMin + _def.xMax) * 0.5f;
    const float centerY = (_def.yMin + _def.yMax) * 0.5f;

    // 45도 비켜서 시작한다 -- 존 가운데끼리 잇는 길(가로·세로)과 겹치지 않는다.
    constexpr float kStartAngle = std::numbers::pi_v<float> * 0.25f;
    for (const auto index : std::views::iota(0, std::max(count, 0)))
    {
        const float angle = kStartAngle + 2.0f * std::numbers::pi_v<float> * static_cast<float>(index)
                                              / static_cast<float>(count);
        const Common::Position home{centerX + std::cos(angle) * kMonsterRingRadius,
                                    centerY + std::sin(angle) * kMonsterRingRadius};
        _unitContainer.AddUnit(std::make_shared<Monster>(Common::UnitId{Core::Ruid::Create()}, _def.zoneId, home));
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

void Zone::Fanout(const PacketId innerPacketId, const std::span<const byte> payload,
                  const Core::SessionId excludeClientSessionId) const
{
    auto targets = _unitContainer.CollectClientSessionIds();
    std::erase(targets, excludeClientSessionId);
    FanoutTo(std::move(targets), innerPacketId, payload);
}

void Zone::FanoutTo(std::vector<Core::SessionId> targets, const PacketId innerPacketId,
                    const std::span<const byte> payload) const
{
    const auto target = Ids().ZoneTarget(_def.zoneId);
    if (!target.broadcast.IsValid() || targets.empty())
    {
        return;
    }

    Core::PushMsg<Core::EProducerType::Broadcast>(
        EZoneMsg::Fanout, target.broadcast, target.broadcastOwner,
        FanoutBody{std::move(targets), innerPacketId,
                   std::vector<byte>(payload.begin(), payload.end())});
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
