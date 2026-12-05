#include "pch.h"
#include "Zone/CombatResolver.h"

#include "Monster/Monster.h"
#include "Monster/MonsterAiComponent.h"
#include "Unit/CombatComponent.h"
#include "Unit/GhostUnit.h"
#include "Unit/Unit.h"
#include "Zone/Zone.h"

std::expected<PendingHit, Common::EAttackReject>
CombatResolver::Request(Unit& attacker, const Common::UnitId targetId, const Common::ESkill skill,
                        const Common::SkillSpec& spec, const Clock::time_point now)
{
    using enum Common::EAttackReject;

    if (attacker.IsDead())
    {
        return std::unexpected(AttackerDead);
    }

    if (targetId == attacker.GetUnitId())
    {
        return std::unexpected(NoTarget);
    }

    const auto target = _zone.Units().FindUnit(targetId);
    if (!target)
    {
        // 경계 너머(고스트)면 고스트 위치로 판정하고 원래 존에 보낸다. 고스트도 아니면 대상 없음.
        return RequestGhost(attacker, targetId, skill, spec, now);
    }
    if (target->Find<CombatComponent>() == nullptr)
    {
        return std::unexpected(NoTarget);
    }
    if (target->IsDead())
    {
        return std::unexpected(TargetDead);
    }

    const auto from = attacker.GetPosition();
    const auto to = target->GetPosition();
    if (std::hypot(to.x - from.x, to.y - from.y) > spec.range)
    {
        return std::unexpected(OutOfRange);
    }

    if (!attacker.Get<CombatComponent>().WLock()->TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
    {
        return std::unexpected(Cooldown);
    }

    const PendingHit hit{
        .attacker = attacker.GetUnitId(),
        .target = targetId,
        .skill = skill,
        .damage = spec.damage,
        .applyAt = now + std::chrono::milliseconds{spec.hitDelayMs},
        .attackerAt = from,
        .targetAt = to,
    };

    {
        std::scoped_lock lock(_pendingMutex);
        _pending.push_back(hit);
    }
    return hit;
}

std::expected<PendingHit, Common::EAttackReject>
CombatResolver::RequestGhost(Unit& attacker, const Common::UnitId targetId, const Common::ESkill skill,
                             const Common::SkillSpec& spec, const Clock::time_point now)
{
    using enum Common::EAttackReject;

    // 시야 격자에서 찾는다(BASIC 레인이라 고스트 표는 못 본다 -- 그 고스트를 보낸 존은 2단계(TICK)가 고른다).
    const auto ghost = _zone.FindGhost(targetId);
    if (!ghost)
    {
        return std::unexpected(NoTarget);
    }
    if (ghost->GetHp() <= 0)
    {
        return std::unexpected(TargetDead);
    }

    // 고스트 위치는 최대 약 두 틱 늦다. 그만큼 여유를 준다(결정 ②). 공격자 위치는 서버가 확정한 이 존의 값이다(결정 ⑥).
    const auto from = attacker.GetPosition();
    const auto to = ghost->GetPosition();
    if (std::hypot(to.x - from.x, to.y - from.y) > spec.range + Common::kGhostRangeSlack)
    {
        return std::unexpected(OutOfRange);
    }

    if (!attacker.Get<CombatComponent>().WLock()->TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
    {
        return std::unexpected(Cooldown);
    }

    const PendingHit hit{
        .attacker = attacker.GetUnitId(),
        .target = targetId,
        .skill = skill,
        .damage = spec.damage,
        .applyAt = now + std::chrono::milliseconds{spec.hitDelayMs},
        .attackerAt = from,
        .targetAt = to,
        .route = PendingHit::ERoute::Outgoing,
    };

    {
        std::scoped_lock lock(_pendingMutex);
        _pending.push_back(hit);
    }
    return hit;
}

void CombatResolver::EnqueueIncoming(const Common::GhostHit& hit)
{
    // 적용 시각은 "지금 이미 지남" -- 다음 Resolve 에서 바로 깎는다. 지연(hitDelayMs)은 판정한 존이 이미 기다렸다.
    std::scoped_lock lock(_pendingMutex);
    _pending.push_back(PendingHit{
        .attacker = hit.attacker,
        .target = hit.target,
        .skill = hit.skill,
        .damage = hit.damage,
        .applyAt = Clock::time_point::min(),
        .attackerAt = hit.attackerAt,
        .targetAt = hit.targetAt,
        .route = PendingHit::ERoute::Incoming,
    });
}

int32_t CombatResolver::RequestArea(Unit& attacker, const std::span<const Common::UnitId> targets, const Common::ESkill skill,
                                    const Common::SkillSpec& spec, const Clock::time_point now)
{
    if (attacker.IsDead())
    {
        return 0;
    }

    const auto from = attacker.GetPosition();
    std::vector<std::pair<Common::UnitId, Common::Position>> hits;
    for (const auto targetId : targets)
    {
        const auto target = targetId == attacker.GetUnitId() ? nullptr : _zone.Units().FindUnit(targetId);
        if (!target || target->Find<CombatComponent>() == nullptr || target->IsDead())
        {
            continue;
        }
        const auto to = target->GetPosition();
        if (std::hypot(to.x - from.x, to.y - from.y) <= spec.range)
        {
            hits.emplace_back(targetId, to);
        }
    }

    if (hits.empty() ||
        !attacker.Get<CombatComponent>().WLock()->TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
    {
        return 0;
    }

    std::scoped_lock lock(_pendingMutex);
    for (const auto& [targetId, to] : hits)
    {
        _pending.push_back(PendingHit{
            .attacker = attacker.GetUnitId(),
            .target = targetId,
            .skill = skill,
            .damage = spec.damage,
            .applyAt = now + std::chrono::milliseconds{spec.hitDelayMs},
            .attackerAt = from,
            .targetAt = to,
        });
    }
    return static_cast<int32_t>(hits.size());
}

void CombatResolver::Resolve(const Clock::time_point now)
{
    std::vector<PendingHit> due;
    {
        std::scoped_lock lock(_pendingMutex);
        if (_pending.empty())
        {
            return;
        }

        // 때가 된 것만 꺼내고 나머지는 넣은 순서대로 남긴다.
        const auto notYet = std::ranges::stable_partition(_pending, [now](const PendingHit& hit) { return hit.applyAt <= now; });
        due.assign(std::make_move_iterator(_pending.begin()), std::make_move_iterator(notYet.begin()));
        _pending.erase(_pending.begin(), notYet.begin());
    }

    for (const auto& hit : due)
    {
        // 경계 너머 타격은 여기서 깎지 않는다. 고스트 조각에 실어 대상의 원래 존으로 보낸다(그 존이 깎고 알린다).
        if (hit.route == PendingHit::ERoute::Outgoing)
        {
            _zone.ForwardHit(hit);
            continue;
        }

        // 판정과 적용 사이에 대상이 떠났거나, 다른 공격이 먼저 죽였을 수 있다 -- 다시 본다.
        // 옆 존이 보낸 타격의 대상이 없거나 존 이동 중이면 버리고 센다(결정 ③ -- 새 주인 존으로 넘겨주지 않는다).
        const auto target = _zone.Units().FindUnit(hit.target);
        auto* const combat = target && !target->IsCrossingZone() ? target->Find<CombatComponent>() : nullptr;
        if (combat == nullptr)
        {
            if (hit.route == PendingHit::ERoute::Incoming)
            {
                ++_incoming.dropped;
            }
            continue;
        }

        // 적용할 때 공격자가 죽어 있으면 그 적중은 버린다(서로 죽이는 공격이 같은 틱에 판정되면 먼저 적용된 쪽만 들어간다).
        // 지금은 지연이 0이라 같은 Resolve 의 앞선 적중으로 죽은 경우와, 판정(BASIC)과 적용(TICK) 사이의 Resolve 에서 죽은
        // 경우가 해당한다. hitDelayMs 를 쓰게 되면 날아가던 공격도 버려지므로 그때 다시 정한다. 존을 떠난 공격자는 판정 때 살아 있었으므로 그대로 들어간다.
        // 옆 존 타격(Incoming)은 보지 않는다 -- 경계에서는 서로 동시에 죽을 수 있다(결정 ④). 공격자가 그 사이 이 존으로 옮겨 와
        // 쓰러졌어도 이미 판정된 타격이므로 들어간다.
        if (const auto attacker = hit.route == PendingHit::ERoute::Local ? _zone.Units().FindUnit(hit.attacker) : nullptr;
            attacker && attacker->IsDead())
        {
            continue;
        }

        const auto result = combat->WLock()->TakeDamage(hit.damage, now);
        if (hit.route == PendingHit::ERoute::Incoming)
        {
            ++(result ? _incoming.applied : _incoming.dropped);
        }
        if (!result)
        {
            continue;
        }

        // 몬스터는 때린 사람을 기억한다. 다음 틱에 대상이 없으면 그 사람을 쫓는다.
        if (auto* const ai = target->Find<MonsterAiComponent>())
        {
            ai->WLock()->OnAttacked(hit.attacker);
        }

        // 피격은 Near 에만. 죽인 한 방은 Far 까지 -- 멀리서도 쓰러지는 것은 보인다.
        const Common::Z2CAttackNotify notify{hit.attacker, hit.target, hit.skill, result->damage, result->hpAfter,
                                             hit.attackerAt, hit.targetAt};
        if (result->killed)
        {
            _zone.NotifyVisible(hit.target, notify);
        }
        else
        {
            _zone.NotifyNear(hit.target, notify);
        }

        if (result->killed)
        {
            LOG.Info(ELogCategory::Zone, "유닛 사망")
                .KV("Zone", _zone.GetZoneId()).KV("Attacker", hit.attacker).KV("Target", hit.target)
                .KV("Skill", std::to_underlying(hit.skill));

            // 몬스터는 죽은 자리에 룻을 떨어뜨린다(같은 TICK 스레드라 LootSpawner 를 바로 부른다).
            if (target->GetType() == Unit::EType::Monster)
            {
                _zone.Loots().Drop(static_cast<const Monster&>(*target).GetSpec(), target->GetPosition(), now);
            }
        }
    }
}

size_t CombatResolver::GetPendingCount() const
{
    std::scoped_lock lock(_pendingMutex);
    return _pending.size();
}
