#include "pch.h"
#include "Zone/CombatResolver.h"

#include "Monster/Monster.h"
#include "Monster/MonsterAiComponent.h"
#include "Unit/CombatComponent.h"
#include "Unit/GhostUnit.h"
#include "Unit/Unit.h"
#include "Zone/Zone.h"

namespace
{
    [[nodiscard]] float Distance(const Common::Position a, const Common::Position b) noexcept
    {
        return std::hypot(b.x - a.x, b.y - a.y);
    }

    // 클라이언트가 보낸 공격(플레이어)만 지연 여유를 받는다. 몬스터는 서버 위치로 바로 판정한다.
    [[nodiscard]] float LagSlackOf(const Unit& attacker) noexcept
    {
        return attacker.IsPlayer() ? Common::kClientLagSlack : 0.0f;
    }

    // 투사체가 거리만큼 날아가는 시간. 투사체가 아니면 0.
    [[nodiscard]] std::chrono::milliseconds FlightTime(const Common::SkillSpec& spec, const float distance) noexcept
    {
        if (spec.projectileSpeed <= 0.0f)
        {
            return std::chrono::milliseconds{0};
        }
        return std::chrono::milliseconds{static_cast<int64_t>(std::lround(distance / spec.projectileSpeed * 1000.0f))};
    }
}

std::expected<CombatResolver::Aim, Common::EAttackReject>
CombatResolver::FindAim(const Unit& attacker, const Common::UnitId targetId, const float range) const
{
    using enum Common::EAttackReject;

    if (targetId == attacker.GetUnitId())
    {
        return std::unexpected(NoTarget);
    }

    const auto from = attacker.GetPosition();
    const float lagSlack = LagSlackOf(attacker);
    if (const auto target = _zone.Units().FindUnit(targetId))
    {
        if (target->Find<CombatComponent>() == nullptr)
        {
            return std::unexpected(NoTarget);
        }
        if (target->IsDead())
        {
            return std::unexpected(TargetDead);
        }
        const auto to = target->GetPosition();
        if (Distance(from, to) > range + lagSlack)
        {
            return std::unexpected(OutOfRange);
        }
        return Aim{to, PendingHit::ERoute::Local};
    }

    // 경계 너머(고스트)면 고스트 위치로 판정하고 원래 존에 보낸다. 고스트도 아니면 대상 없음.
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
    const auto to = ghost->GetPosition();
    if (Distance(from, to) > range + lagSlack + Common::kGhostRangeSlack)
    {
        return std::unexpected(OutOfRange);
    }
    return Aim{to, PendingHit::ERoute::Outgoing};
}

std::expected<PendingHit, Common::EAttackReject>
CombatResolver::Request(Unit& attacker, const Common::UnitId targetId, const Common::SkillId skill,
                        const Common::SkillSpec& spec, const Clock::time_point now)
{
    if (attacker.IsDead())
    {
        return std::unexpected(Common::EAttackReject::AttackerDead);
    }

    const auto aim = FindAim(attacker, targetId, spec.range);
    if (!aim)
    {
        return std::unexpected(aim.error());
    }

    // 쿨다운(과 시전 중인가)은 맨 뒤 -- 거절된 헛손질이 쿨다운을 태우지 않는다.
    if (const auto begun = attacker.Get<CombatComponent>().WLock()->TryBeginSkill(skill, spec, now); !begun)
    {
        return std::unexpected(begun.error());
    }

    const auto from = attacker.GetPosition();
    const auto flight = FlightTime(spec, Distance(from, aim->at));
    const PendingHit hit{
        .attacker = attacker.GetUnitId(),
        .target = targetId,
        .skill = skill,
        .damage = spec.damage,
        .applyAt = now + flight,
        .attackerAt = from,
        .targetAt = aim->at,
        .route = aim->route,
        .projectile = spec.projectileSpeed > 0.0f,
    };

    // 출발 통지를 적중 큐보다 먼저 -- 큐에 들어가면 Resolve 가 언제든 적용할 수 있어 결과가 출발보다 먼저 나갈 수 있다(리뷰 C1-01).
    if (hit.projectile)
    {
        NotifySkill(hit.attacker, Common::Z2CSkillNotify{hit.attacker, targetId, skill, Common::ESkillPhase::Launch,
                                                         static_cast<int32_t>(flight.count()), from, aim->at});
    }
    PushHit(hit);
    return hit;
}

std::expected<void, Common::EAttackReject>
CombatResolver::RequestSkill(Unit& attacker, const Common::UnitId targetId, const Common::SkillSpec& spec,
                             const Clock::time_point now)
{
    // 자기 효과(반사 처치): 대상·모양 없이 쿨다운을 쓰고 효과를 켠다. 둘레에 켜졌다고 알려 머리 위에 표시하게 한다.
    // 생존 확인은 켜기와 같은 잠금 안(TryBeginSelfEffect)이다 -- 따로 보면 그 사이에 쓰러진 채 켜진다(리뷰 C1-03).
    if (spec.IsSelf())
    {
        if (const auto begun = attacker.Get<CombatComponent>().WLock()->TryBeginSelfEffect(spec, now); !begun)
        {
            return std::unexpected(begun.error());
        }
        const auto at = attacker.GetPosition();
        NotifySkill(attacker.GetUnitId(), Common::Z2CSkillNotify{attacker.GetUnitId(), Common::UnitId{}, spec.id,
                                                                 Common::ESkillPhase::EffectStart, static_cast<int32_t>(spec.durationMs),
                                                                 at, at});
        return {};
    }

    // 한 대상 기술은 평소 한 대상 판정 그대로다(시전이 없다 -- ValidateSkill(Data/SkillTable) 이 막는다).
    if (!spec.IsArea())
    {
        const auto hit = Request(attacker, targetId, spec.id, spec, now);
        return hit ? std::expected<void, Common::EAttackReject>{} : std::unexpected(hit.error());
    }

    if (attacker.IsDead())
    {
        return std::unexpected(Common::EAttackReject::AttackerDead);
    }

    const auto from = attacker.GetPosition();
    PendingCast cast{
        .caster = attacker.GetUnitId(),
        .spec = spec,
        .casterAt = from,
        .aimAt = from,
        .fireAt = now + std::chrono::milliseconds{spec.castMs},
    };
    if (spec.NeedsTarget())
    {
        const auto aim = FindAim(attacker, targetId, spec.range);
        if (!aim)
        {
            return std::unexpected(aim.error());
        }
        cast.target = targetId;
        // 조준은 사거리 + 여유까지 받아 주지만 모양의 중심은 사거리 안으로 당긴다(여유가 두 번 붙어 Near 밖을 덮지 않게, 리뷰 R1).
        cast.aimAt = SkillArea::AimWithinRange(spec, from, aim->at);
    }

    if (const auto begun = attacker.Get<CombatComponent>().WLock()->TryBeginSkill(spec.id, spec, now); !begun)
    {
        return std::unexpected(begun.error());
    }

    if (spec.castMs == 0)
    {
        Fire(attacker, cast, now);
        return {};
    }

    // 결과보다 먼저 둘레에 "무엇이 어디로 오는가"를 알린다. 클라이언트는 조준점에 모양을 그려 피할 수 있게 한다.
    // 통지가 시전 큐 적재보다 먼저다 -- 큐에 먼저 넣으면 그 틈에 TICK 의 Resolve 가 꺼내 취소해 CastCancel 이 CastStart 보다
    // 먼저 BROADCAST 레인에 들어갈 수 있다(리뷰 C1-01). 큐에 들어가기 전엔 취소될 수 없다.
    NotifySkill(cast.caster, Common::Z2CSkillNotify{cast.caster, cast.target, spec.id, Common::ESkillPhase::CastStart,
                                                    static_cast<int32_t>(spec.castMs), cast.casterAt, cast.aimAt});

    // 시전을 시작한 객체를 기억한다(같은 id 로 다시 들어온 다른 객체에 넘기지 않게, 리뷰 R2). 컨테이너에 없는 공격자면 비워 두고
    // Resolve 가 "떠난 시전자"로 버린다.
    if (auto self = _zone.Units().FindUnit(cast.caster); self.get() == &attacker)
    {
        cast.casterObject = std::move(self);
    }
    _castsStarted.fetch_add(1, std::memory_order_relaxed);
    {
        std::scoped_lock lock(_castMutex);
        _casts.push_back(std::move(cast));
    }
    return {};
}

void CombatResolver::Fire(Unit& attacker, const PendingCast& cast, const Clock::time_point now)
{
    const auto& spec = cast.spec;
    const auto area = SkillArea::For(spec, cast.casterAt, cast.aimAt);
    const auto targets = CollectAreaTargets(attacker, area);
    (void)RequestArea(attacker, targets, spec.id, spec, area, EAreaCooldown::AlreadyUsed, now);
}

std::vector<Common::UnitId> CombatResolver::CollectAreaTargets(const Unit& attacker, const SkillArea& area) const
{
    // 시전자 Near(3x3)면 충분하다: 닿는 곳 + 지연 여유 + 고스트 여유 <= 시야 한 칸(Zone.cpp static_assert). 여유를 준 모양 전체가
    // 시전자에서 Reach() + 여유 안이라서다(원+대상의 중심은 사거리 안으로 당기고, 직선 모서리는 둥글다 -- SkillArea, 리뷰 R1·R3).
    // 목록을 먼저 받는다 -- 범위 for 의 범위 식에서 잠그면 C++23(P2718)에선 루프 끝까지 격자를 쥔다.
    const auto nearUnits = _zone.Aoi()->Near(attacker.GetUnitId());
    const bool byPlayer = attacker.IsPlayer();
    const float maxSlack = LagSlackOf(attacker) + Common::kGhostRangeSlack;

    std::vector<Common::UnitId> targets;
    for (const auto& unit : nearUnits)
    {
        if (unit.get() == &attacker)
        {
            continue;
        }
        // 플레이어 기술은 몬스터(경계 너머 몬스터 고스트 포함)만, 몬스터 기술은 이 존 플레이어만 맞힌다
        // (몬스터가 경계 너머를 때리는 방향은 아직 없다 -- Docs/zone-boundary-combat.html 7).
        bool wanted = false;
        if (unit->GetType() == Unit::EType::Ghost)
        {
            const auto& ghost = static_cast<const GhostUnit&>(*unit);
            wanted = byPlayer && ghost.GetKind() == Common::EUnitKind::Monster && ghost.GetHp() > 0;
        }
        else if (byPlayer)
        {
            wanted = unit->GetType() == Unit::EType::Monster && !unit->IsDead();
        }
        else
        {
            wanted = unit->IsPlayer() && !unit->IsCrossingZone() && !unit->IsDead();
        }
        if (wanted && area.Contains(unit->GetPosition(), maxSlack))
        {
            targets.push_back(unit->GetUnitId());
        }
    }
    return targets;
}

int32_t CombatResolver::RequestArea(Unit& attacker, const std::span<const Common::UnitId> targets, const Common::SkillId skill,
                                    const Common::SkillSpec& spec, const Clock::time_point now)
{
    const SkillArea around{.shape = Common::ESkillShape::Circle, .origin = attacker.GetPosition(), .size = spec.range};
    return RequestArea(attacker, targets, skill, spec, around, EAreaCooldown::UseIfHit, now);
}

int32_t CombatResolver::RequestArea(Unit& attacker, const std::span<const Common::UnitId> targets, const Common::SkillId skill,
                                    const Common::SkillSpec& spec, const SkillArea& area, const EAreaCooldown cooldown,
                                    const Clock::time_point now)
{
    if (attacker.IsDead())
    {
        return 0;
    }

    struct Candidate
    {
        Common::UnitId id;
        Common::Position at;
        PendingHit::ERoute route;
        float fromOrigin;
    };

    const auto from = attacker.GetPosition();
    const float lagSlack = LagSlackOf(attacker);
    std::vector<Candidate> hits;
    for (const auto targetId : targets)
    {
        if (targetId == attacker.GetUnitId())
        {
            continue;
        }
        Common::Position at{};
        PendingHit::ERoute route = PendingHit::ERoute::Local;
        float slack = lagSlack;
        if (const auto target = _zone.Units().FindUnit(targetId))
        {
            if (target->Find<CombatComponent>() == nullptr || target->IsDead())
            {
                continue;
            }
            at = target->GetPosition();
        }
        else if (const auto ghost = _zone.FindGhost(targetId); ghost && ghost->GetHp() > 0)
        {
            // 경계 너머 대상: 고스트 위치는 늦으므로 여유를 더하고, 원래 존으로 보낸다.
            at = ghost->GetPosition();
            route = PendingHit::ERoute::Outgoing;
            slack += Common::kGhostRangeSlack;
        }
        else
        {
            continue;
        }
        if (area.Contains(at, slack))
        {
            hits.push_back(Candidate{targetId, at, route, area.DistanceFromOrigin(at)});
        }
    }

    // 모양 중심에서 가까운 것부터 maxTargets 까지(같은 거리면 id 순서 -- 실행마다 같은 결과).
    std::ranges::sort(hits, [](const Candidate& a, const Candidate& b) { return std::tie(a.fromOrigin, a.id) < std::tie(b.fromOrigin, b.id); });
    if (spec.maxTargets > 0 && hits.size() > spec.maxTargets)
    {
        hits.resize(spec.maxTargets);
    }

    if (hits.empty())
    {
        return 0;
    }
    if (cooldown == EAreaCooldown::UseIfHit &&
        !attacker.Get<CombatComponent>().WLock()->TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
    {
        return 0;
    }

    std::scoped_lock lock(_pendingMutex);
    for (const auto& hit : hits)
    {
        _pending.push_back(PendingHit{
            .attacker = attacker.GetUnitId(),
            .target = hit.id,
            .skill = skill,
            .damage = spec.damage,
            .applyAt = now,
            .attackerAt = from,
            .targetAt = hit.at,
            .route = hit.route,
        });
    }
    return static_cast<int32_t>(hits.size());
}

void CombatResolver::PushHit(const PendingHit& hit)
{
    std::scoped_lock lock(_pendingMutex);
    _pending.push_back(hit);
}

void CombatResolver::NotifySkill(const Common::UnitId caster, const Common::Z2CSkillNotify& notify) const
{
    _zone.NotifyNear(caster, notify);
}

void CombatResolver::EnqueueIncoming(const Common::GhostHit& hit)
{
    // 적용 시각은 "지금 이미 지남" -- 다음 Resolve 에서 바로 깎는다. 투사체 시간은 판정한 존이 이미 기다렸다.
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

void CombatResolver::Resolve(const Clock::time_point now)
{
    // ── 시전 ── 취소할 것은 취소하고, 때가 된 것은 쏜다(쏜 적중은 바로 아래에서 같은 틱에 들어간다).
    // 잠금 안에서는 버퍼만 바꾼다(_casts 는 빈 채 이전 용량을 받는다). 처리는 잠금 밖에서 제자리로 하고, 아직 시전 중인 것만
    // 앞으로 모아 되돌린다 -- 틱마다 새 벡터를 잡지 않는다(리뷰 C1-08).
    {
        std::scoped_lock lock(_castMutex);
        _castsInResolve.swap(_casts);
    }
    auto kept = _castsInResolve.begin();
    auto cast = _castsInResolve.begin();
    try
    {
        for (; cast != _castsInResolve.end(); ++cast)
        {
            if (!ResolveCast(*cast, now))
            {
                if (kept != cast)
                {
                    *kept = std::move(*cast);
                }
                ++kept;
            }
        }
    }
    catch (...)
    {
        // 처리 중 예외(통지·대상 찾기의 할당). 끝난 것(쏨·취소)만 빼고 아직 시전 중인 것 [begin, kept)와 처리 못 한 것 (cast, end)는
        // 되돌린다 -- 버리면 그 시전자의 시전 중 표시를 풀 곳이 없다(리뷰 C1-01). 던진 시전은 쏘다가 던졌을 수 있어 되돌리지 않는다
        // (다시 쏘면 두 번 맞는다, 리뷰 C1-04). 던진 시전의 표시는 한 번 더 푼다(같은 기술일 때만 푸는 noexcept) -- 지금 할당하는 곳
        // (CastCancel 통지, Fire 의 대상 찾기·RequestArea)은 모두 ResolveCast 의 EndCast 뒤라, 이 줄이 실제로 푸는 것은 EndCast 앞의
        // 잠금 예외뿐이고 뒤에 EndCast 앞에서 던지는 곳이 생겨도 표시가 남지 않게 둔 방어다.
        // 순서: 끝난 시전 [kept, cast]를 먼저 빼고 되돌린 뒤 푼다. EndCast 의 WLock 이 던져도 이미 쏜 시전이 _castsInResolve 에 남아
        // 다음 틱에 다시 나가지 않는다(리뷰 C1-03). 잠금 예외는 일부러 만들 수 없어 이 순서는 TC 가 없다.
        const std::weak_ptr<Unit> thrownCaster = cast->casterObject;
        const Common::SkillId thrownSkill = cast->spec.id;
        _castsInResolve.erase(kept, std::next(cast));
        RequeueCasts();
        if (const auto caster = thrownCaster.lock())
        {
            caster->Get<CombatComponent>().WLock()->EndCast(thrownSkill);
        }
        throw;
    }
    _castsInResolve.erase(kept, _castsInResolve.end());
    RequeueCasts();

    // ── 적중 ──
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
        // 같은 Resolve 의 앞선 적중으로 죽은 경우와, 판정(BASIC)과 적용(TICK) 사이의 Resolve 에서 죽은 경우가 해당한다.
        // 투사체는 이미 날아가고 있으므로 쏜 사람이 그사이 쓰러져도 닿는다. 존을 떠난 공격자는 판정 때 살아 있었으므로 그대로 들어간다.
        // 옆 존 타격(Incoming)은 보지 않는다 -- 경계에서는 서로 동시에 죽을 수 있다(결정 ④). 공격자가 그 사이 이 존으로 옮겨 와
        // 쓰러졌어도 이미 판정된 타격이므로 들어간다.
        if (const auto attacker = hit.route == PendingHit::ERoute::Local && !hit.projectile ? _zone.Units().FindUnit(hit.attacker) : nullptr;
            attacker && attacker->IsDead())
        {
            continue;
        }

        // 반사 처치(Docs/farming.html): 켜 둔 플레이어를 이 존의 몬스터가 때리면 그 한 방은 막고 몬스터가 죽는다(처치자 = 그 플레이어).
        // 플레이어가 때린 것(PvP)과 옆 존이 보낸 타격(Incoming -- 공격자가 다른 존 프로세스에 있어 여기서 죽일 수 없다)은 평소대로 깎는다.
        // 생존과 반사 상태는 같은 잠금으로 한 번에 본다: 같은 Resolve 의 앞선 적중(치명적 PvP 등)으로 쓰러졌으면 반사하지 않고 아래 평소 길에서
        // TakeDamage 가 버린다(리뷰 R1·C1-01 -- 죽은 사람이 몬스터를 반사 처치하고 HP 0 대상에 피해 0 통지·즉시 지급 제안이 나가던 것).
        if (hit.route == PendingHit::ERoute::Local && target->IsPlayer())
        {
            if (const auto reflect = combat->RLock()->GetReflectView(now))
            {
                if (const auto attacker = _zone.Units().FindUnit(hit.attacker);
                    attacker && attacker->GetType() == Unit::EType::Monster && !attacker->IsDead())
                {
                    ReflectKill(*target, *attacker, hit, reflect->skill, reflect->hp, now);
                    continue;
                }
            }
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

        // 피격은 Near 에만. 죽인 한 방은 Far 까지 -- 멀리서도 쓰러지는 것은 보인다. 때린 사람 본인에게는 둘레와 상관없이 간다.
        _zone.NotifyAttack(Common::Z2CAttackNotify{hit.attacker, hit.target, hit.skill, result->damage, result->hpAfter,
                                                   hit.attackerAt, hit.targetAt},
                           result->killed);

        if (result->killed)
        {
            OnKilled(*target, hit.attacker, hit.skill, hit.route, false, now);
        }
    }
}

void CombatResolver::OnKilled(const Unit& target, const Common::UnitId killer, const Common::SkillId skill,
                              const PendingHit::ERoute route, const bool byReflect, const Clock::time_point now)
{
    _zone.Perf().AddKill();
    LOG.Info(ELogCategory::Zone, "유닛 사망")
        .KV("Zone", _zone.GetZoneId()).KV("Attacker", killer).KV("Target", target.GetUnitId())
        .KV("Skill", skill.Value()).KV("Reflect", byReflect);

    // 몬스터는 죽은 자리에 룻을 떨어뜨린다(같은 TICK 스레드라 LootSpawner 를 바로 부른다). 처치자가 이 존 플레이어면 존이 그 룻을
    // 바로 넣어 주도록 처치자의 BASIC 레인으로 넘긴다(Zone::OfferKillLoot -- 못 넣으면 바닥에 그대로 남는다).
    if (target.GetType() == Unit::EType::Monster)
    {
        const auto& spec = static_cast<const Monster&>(target).GetSpec();
        auto loots = _zone.Loots().Drop(spec, target.GetPosition(), now);
        _zone.OfferKillLoot(killer, route, byReflect, std::move(loots), spec.exp);   // 경험치도 같은 길(Docs/levels.html)
    }
}

void CombatResolver::ReflectKill(const Unit& player, Unit& monster, const PendingHit& hit, const Common::SkillId reflectSkill,
                                 const int32_t playerHp, const Clock::time_point now)
{
    ++_reflectKills;

    // 막은 한 방도 알린다(피해 0) -- 둘레는 몬스터가 휘두른 것을 보고, 맞은 사람은 0 을 본다. HP 는 반사를 확인한 그 시점 값이다.
    _zone.NotifyAttack(Common::Z2CAttackNotify{hit.attacker, hit.target, hit.skill, 0, playerHp, hit.attackerAt, hit.targetAt}, false);

    // 남은 HP 전부를 깎는다(TakeDamage 가 남은 만큼만 깎는다). 죽지 않는 테스트 몹은 다시 차서 죽지 않는다.
    const auto result = monster.Get<CombatComponent>().WLock()->TakeDamage(std::numeric_limits<int32_t>::max(), now);
    if (!result)
    {
        return;
    }
    _zone.NotifyAttack(Common::Z2CAttackNotify{player.GetUnitId(), monster.GetUnitId(), reflectSkill, result->damage, result->hpAfter,
                                               player.GetPosition(), monster.GetPosition()},
                       result->killed);
    if (result->killed)
    {
        OnKilled(monster, player.GetUnitId(), reflectSkill, PendingHit::ERoute::Local, true, now);
    }
}

void CombatResolver::RequeueCasts()
{
    if (!_castsInResolve.empty())
    {
        // 그사이 들어온 새 시전보다 앞에(시작 순서대로).
        std::scoped_lock lock(_castMutex);
        _casts.insert(_casts.begin(), std::make_move_iterator(_castsInResolve.begin()), std::make_move_iterator(_castsInResolve.end()));
    }
    _castsInResolve.clear();
}

bool CombatResolver::ResolveCast(const PendingCast& cast, const Clock::time_point now)
{
    // 시전을 시작한 그 객체가 아직 이 존에 있어야 한다. 컨테이너에서 빠졌거나(접속 종료·존 이동 완료) 같은 id 의 다른 객체로
    // 바뀌었으면(나갔다 다시 들어옴, 리뷰 R2) 알리지 않고 버린다 -- 떠난 시전자는 둘레가 없고, 새 객체의 시전 중 표시는 건드리지 않는다.
    const auto caster = cast.casterObject.lock();
    if (!caster || _zone.Units().FindUnit(cast.caster) != caster)
    {
        ++_castsCanceled;
        return true;
    }

    const bool moved = Distance(caster->GetPosition(), cast.casterAt) > Common::kCastMoveTolerance;
    if (caster->IsDead() || caster->IsCrossingZone() || moved)
    {
        // 취소. 쿨다운은 돌려주지 않는다(단순한 규칙 -- 시전을 시작한 순간 썼다).
        ++_castsCanceled;
        caster->Get<CombatComponent>().WLock()->EndCast(cast.spec.id);
        NotifySkill(cast.caster, Common::Z2CSkillNotify{cast.caster, cast.target, cast.spec.id,
                                                        Common::ESkillPhase::CastCancel, 0, cast.casterAt, cast.aimAt});
        return true;
    }
    if (cast.fireAt > now)
    {
        return false;
    }
    ++_castsFired;
    caster->Get<CombatComponent>().WLock()->EndCast(cast.spec.id);
    Fire(*caster, cast, now);
    return true;
}

size_t CombatResolver::GetPendingCount() const
{
    std::scoped_lock lock(_pendingMutex);
    return _pending.size();
}

size_t CombatResolver::GetCastingCount() const
{
    std::scoped_lock lock(_castMutex);
    return _casts.size();
}

CombatResolver::CastStats CombatResolver::TakeCastStats() noexcept
{
    return CastStats{
        .started = _castsStarted.exchange(0, std::memory_order_relaxed),
        .fired = std::exchange(_castsFired, 0),
        .canceled = std::exchange(_castsCanceled, 0),
    };
}
