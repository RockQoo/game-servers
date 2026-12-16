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
    // 밀린 몬스터가 서 있는 시간. 클라이언트가 미끄러지는 연출(약 0.2초)이 끝나고 조금 더.
    constexpr float kKnockedPauseSeconds = 0.4f;
    constexpr float kMsPerSecond = 1000.0f;
    // 밀기 방향을 정하지 못할 만큼 가까운 거리
    constexpr float kMinKnockDirectionDistance = 0.01f;

    [[nodiscard]] float Distance(const Common::Position a, const Common::Position b) noexcept
    {
        return std::hypot(b.x - a.x, b.y - a.y);
    }

    // 몬스터는 서버 위치로 바로 판정하므로 지연 여유가 없다.
    [[nodiscard]] float LagSlackOf(const Unit& attacker) noexcept
    {
        return attacker.IsPlayer() ? Common::kClientLagSlack : 0.0f;
    }

    [[nodiscard]] std::chrono::milliseconds FlightTime(const Common::SkillSpec& spec, const float distance) noexcept
    {
        if (spec.projectileSpeed <= 0.0f)
        {
            return std::chrono::milliseconds{0};
        }
        return std::chrono::milliseconds{
            static_cast<int64_t>(std::lround(distance / spec.projectileSpeed * kMsPerSecond))};
    }

    // 동작 시작(시전 끝)에서 index 번째 타격까지.
    [[nodiscard]] std::chrono::milliseconds HitOffset(const Common::SkillSpec& spec, const size_t index) noexcept
    {
        return std::chrono::milliseconds{spec.HitTimeMs(index)};
    }

    // 여러 번 때리는 기술은 마지막 타격만 민다(샌드박스와 같다: 앞 타격에 밀면 다음 타격이 빗나간다).
    [[nodiscard]] float KnockbackFor(const Common::SkillSpec& spec, const bool isLastHit) noexcept
    {
        return isLastHit ? spec.knockback : 0.0f;
    }

    // 존은 반열린 구간이라 끝 값은 옆 존 몫이다: 경계를 넘기면 존 이동 없이 옆 존 땅에 서 버린다.
    constexpr float kEdgeInset = 0.01f;
    [[nodiscard]] Common::Position ClampIntoZone(const ZoneDef& zone, const Common::Position at) noexcept
    {
        return Common::Position{std::clamp(at.x, zone.xMin, zone.xMax - kEdgeInset),
                                 std::clamp(at.y, zone.yMin, zone.yMax - kEdgeInset)};
    }

    // 가까운 것부터 maxTargets 개. 0 = 제한 없음.
    template <typename T>
    void TrimToMaxTargets(std::vector<T>& hits, const uint8_t maxTargets)
    {
        if (maxTargets > 0 && hits.size() > maxTargets)
        {
            hits.resize(maxTargets);
        }
    }

    // 플레이어는 몬스터(고스트 포함)를, 몬스터는 이 존 플레이어를 노린다.
    // 한계: 몬스터가 경계 너머 플레이어를 때리는 방향은 아직 없다(Docs/zone-boundary-combat.html 7).
    [[nodiscard]] bool IsAreaCandidate(const bool isPlayerAttacker, const Unit& unit)
    {
        if (unit.GetType() == Unit::EType::Ghost)
        {
            const auto& ghost = static_cast<const GhostUnit&>(unit);
            return isPlayerAttacker && ghost.GetKind() == Common::EUnitKind::Monster && ghost.GetHp() > 0;
        }
        if (isPlayerAttacker)
        {
            return unit.GetType() == Unit::EType::Monster && !unit.IsDead();
        }
        return unit.IsPlayer() && !unit.IsCrossingZone() && !unit.IsDead();
    }

    constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
    // 여러 개 쏘는 투사체는 보는 방향 가운데로 고르게 퍼진다.
    constexpr float kSpreadCenterRatio = 0.5f;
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

    // 고스트 표(Zone::_ghosts)는 UpdateAoi(TICK 한 스레드) 전용이라 병렬 틱에서 잠금 없이 못 읽는다. 격자에서 찾는다. 보낼 존은 2단계(BuildGhostSync)가 고른다.
    const auto ghost = _zone.FindGhost(targetId);
    if (!ghost)
    {
        return std::unexpected(NoTarget);
    }
    if (ghost->GetHp() <= 0)
    {
        return std::unexpected(TargetDead);
    }
    // 고스트 위치는 최대 약 두 틱 늦어 그만큼 여유를 준다.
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

    // 쿨다운(과 시전 중인가)은 맨 뒤: 거절된 헛손질이 쿨다운을 태우지 않는다.
    if (const auto begun = attacker.Get<CombatComponent>().WLock()->TryBeginSkill(skill, spec, now); !begun)
    {
        return std::unexpected(begun.error());
    }

    const auto from = attacker.GetPosition();
    const auto flight = FlightTime(spec, Distance(from, aim->at));
    const auto firstHit = HitOffset(spec, 0);
    PendingHit hit{
        .attacker = attacker.GetUnitId(),
        .target = targetId,
        .skill = skill,
        .damage = spec.damage,
        .applyAt = now + firstHit + flight,
        .attackerAt = from,
        .targetAt = aim->at,
        .route = aim->route,
        .isProjectile = spec.projectileSpeed > 0.0f,
        .knockback = KnockbackFor(spec, spec.HitCount() == 1),
        .knockFrom = from,
    };
    const auto first = hit;

    // 출발·동작 통지를 적중 큐보다 먼저: 큐에 들어가면 Resolve 가 언제든 적용해 결과가 통지보다 먼저 나갈 수 있다.
    if (hit.isProjectile)
    {
        NotifySkill(hit.attacker,
                    Common::Z2CSkillNotify{hit.attacker, targetId, skill, Common::ESkillPhase::Launch,
                                           static_cast<int32_t>((firstHit + flight).count()), from, aim->at});
    }
    else if (firstHit.count() > 0)
    {
        NotifySkill(hit.attacker, Common::Z2CSkillNotify{hit.attacker, targetId, skill, Common::ESkillPhase::Swing,
                                                         static_cast<int32_t>(firstHit.count()), from, aim->at});
    }

    std::scoped_lock lock(_pendingMutex);
    for (size_t index = 0; index < spec.HitCount(); ++index)
    {
        hit.applyAt = now + HitOffset(spec, index) + flight;
        hit.knockback = KnockbackFor(spec, index + 1 == spec.HitCount());
        _pendingHits.push_back(hit);
    }
    return first;
}

std::expected<void, Common::EAttackReject>
CombatResolver::RequestSkill(Unit& attacker, const Common::UnitId targetId, const Common::SkillSpec& spec,
                             const Clock::time_point now, const Common::Direction aimDir)
{
    // 생존 확인은 켜기와 같은 잠금 안(TryBeginSelfEffect)이다: 따로 보면 그 사이에 쓰러진 채 켜진다.
    if (spec.IsSelf())
    {
        // 점멸은 방향이 있어야 한다(몬스터처럼 방향 없이 부르면 거절).
        const bool isBlink = spec.casterMove == Common::ESkillMove::Blink;
        if (isBlink && !SkillArea::IsUnitDirection(aimDir))
        {
            return std::unexpected(Common::EAttackReject::BadAim);
        }
        if (const auto begun = attacker.Get<CombatComponent>().WLock()->TryBeginSelfEffect(spec, now); !begun)
        {
            return std::unexpected(begun.error());
        }
        const auto at = attacker.GetPosition();
        if (isBlink)
        {
            const Common::Position to{at.x + aimDir.x * spec.moveDistance, at.y + aimDir.y * spec.moveDistance};
            (void)MoveCaster(attacker, spec, Common::UnitId{}, at, to, now);
            return {};
        }
        NotifySkill(attacker.GetUnitId(),
                    Common::Z2CSkillNotify{attacker.GetUnitId(), Common::UnitId{}, spec.id,
                                           Common::ESkillPhase::EffectStart, static_cast<int32_t>(spec.durationMs), at,
                                           at});
        return {};
    }

    // 한 대상 기술은 시전이 없다(Data/SkillTable 이 막는다).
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
        .castEndAt = now + std::chrono::milliseconds{spec.castMs},
        .isSwinging = spec.castMs == 0,
    };
    if (spec.NeedsTarget() && targetId.IsValid())
    {
        const auto aim = FindAim(attacker, targetId, spec.range);
        if (!aim)
        {
            return std::unexpected(aim.error());
        }
        cast.target = targetId;
        // 모양의 중심은 사거리 안으로 당긴다: 여유가 두 번 붙어 Near 밖을 덮지 않게.
        cast.aimAt = SkillArea::AimWithinRange(spec, from, aim->at);
    }
    else if (spec.NeedsTarget())
    {
        // 대상 없이 보는 방향으로: 부채꼴·직선은 방향만 쓰고, 원은 그쪽으로 사거리 끝이 중심이다.
        if (!SkillArea::IsUnitDirection(aimDir))
        {
            return std::unexpected(Common::EAttackReject::NoTarget);
        }
        cast.aimAt = Common::Position{from.x + aimDir.x * spec.range, from.y + aimDir.y * spec.range};
    }

    if (const auto begun = attacker.Get<CombatComponent>().WLock()->TryBeginSkill(spec.id, spec, now); !begun)
    {
        return std::unexpected(begun.error());
    }
    // 돌진은 요청 순간 옮긴다(시전이 없는 기술만 -- SkillTable). 모양은 도착 자리에서 잰다.
    if (spec.IsLunge())
    {
        Lunge(attacker, cast, now);
    }

    if (spec.castMs == 0 && !cast.spec.HasDelayedHits())
    {
        Fire(attacker, cast, true, now);
        // 방패 돌진이 첫 타격을 0 으로 당겼다: TryBeginSkill 은 원래 수치로 시전 중 표시를 세웠고 시전 큐를 타지 않아 풀 곳이 없다.
        if (spec.HasDelayedHits())
        {
            attacker.Get<CombatComponent>().WLock()->EndCast(spec.id);
        }
        return {};
    }

    // 통지가 시전 큐 적재보다 먼저다: 큐에 먼저 넣으면 그 틈에 Resolve 가 꺼내 취소해 CastCancel 이 CastStart 보다 먼저 나갈 수 있다.
    if (spec.castMs > 0)
    {
        NotifySkill(cast.caster,
                    Common::Z2CSkillNotify{cast.caster, cast.target, spec.id, Common::ESkillPhase::CastStart,
                                           static_cast<int32_t>(spec.castMs), cast.casterAt, cast.aimAt});
    }
    else
    {
        NotifySwing(cast);
    }

    cast.casterObject = FindContainedObject(attacker);
    _castsStarted.fetch_add(1, std::memory_order_relaxed);
    {
        std::scoped_lock lock(_castMutex);
        _casts.push_back(std::move(cast));
    }
    return {};
}

void CombatResolver::Fire(Unit& attacker, const PendingCast& cast, const bool isLastHit, const Clock::time_point now)
{
    const auto& spec = cast.spec;
    if (spec.IsStraightProjectile())
    {
        FireProjectiles(attacker, cast, isLastHit, now);
        return;
    }
    if (spec.shape == Common::ESkillShape::Chain)
    {
        FireChain(attacker, cast, now);
        return;
    }
    const auto area = SkillArea::For(spec, cast.casterAt, cast.aimAt);
    const auto targets = CollectAreaTargets(attacker, area, cast.casterAt);
    (void)RequestArea(attacker, targets, spec.id, spec, area, EAreaCooldown::AlreadyUsed, now, isLastHit);
}

std::vector<Common::UnitId> CombatResolver::CollectAreaTargets(const Unit& attacker, const SkillArea& area,
                                                               const Common::Position casterAt) const
{
    // 모양을 잰 자리 칸의 Near 면 충분하다: 여유를 준 모양 전체가 그 자리에서 Reach() + 여유 안이고(SkillArea) 그것이 시야 한 칸
    // 이하다(Zone.cpp static_assert). 시전자의 지금 칸이 아니다 -- 동작 중 걸어가도 고정된 모양 안 대상을 찾아야 한다.
    // 목록을 먼저 받는다: 범위 for 의 범위 식에서 잠그면 C++23(P2718)에선 루프 끝까지 격자를 쥔다.
    const auto nearUnits = _zone.Aoi()->NearAt(casterAt.x, casterAt.y);
    const float maxSlack = LagSlackOf(attacker) + Common::kGhostRangeSlack;

    std::vector<Common::UnitId> targets;
    for (const auto& unit : nearUnits)
    {
        if (unit.get() != &attacker && IsAreaCandidate(attacker.IsPlayer(), *unit) &&
            area.Contains(unit->GetPosition(), maxSlack))
        {
            targets.push_back(unit->GetUnitId());
        }
    }
    return targets;
}

int32_t CombatResolver::RequestArea(Unit& attacker, const std::span<const Common::UnitId> targets,
                                    const Common::SkillId skill, const Common::SkillSpec& spec,
                                    const Clock::time_point now)
{
    const SkillArea around{.shape = Common::ESkillShape::Circle, .origin = attacker.GetPosition(), .size = spec.range};
    return RequestArea(attacker, targets, skill, spec, around, EAreaCooldown::UseIfHit, now);
}

std::vector<CombatResolver::AreaCandidate>
CombatResolver::PickTargets(const Unit& attacker, const std::span<const Common::UnitId> targets,
                            const SkillArea& area) const
{
    const float lagSlack = LagSlackOf(attacker);
    std::vector<AreaCandidate> candidates;
    for (const auto targetId : targets)
    {
        if (targetId == attacker.GetUnitId())
        {
            continue;
        }
        if (auto candidate = FindCandidate(targetId, area, lagSlack))
        {
            candidates.push_back(*candidate);
        }
    }

    std::ranges::sort(candidates, [](const AreaCandidate& a, const AreaCandidate& b)
    {
        return std::tie(a.fromOrigin, a.id) < std::tie(b.fromOrigin, b.id);
    });
    return candidates;
}

std::optional<CombatResolver::AreaCandidate>
CombatResolver::FindCandidate(const Common::UnitId targetId, const SkillArea& area, const float lagSlack) const
{
    std::optional<AreaCandidate> candidate;
    if (const auto target = _zone.Units().FindUnit(targetId))
    {
        if (target->Find<CombatComponent>() != nullptr && !target->IsDead())
        {
            candidate = AreaCandidate{targetId, target->GetPosition(), PendingHit::ERoute::Local, 0.0f, lagSlack};
        }
    }
    else if (const auto ghost = _zone.FindGhost(targetId); ghost && ghost->GetHp() > 0)
    {
        // 고스트 위치는 늦으므로 여유를 더한다.
        candidate = AreaCandidate{targetId, ghost->GetPosition(), PendingHit::ERoute::Outgoing, 0.0f,
                                  lagSlack + Common::kGhostRangeSlack};
    }
    if (!candidate || !area.Contains(candidate->at, candidate->slack))
    {
        return std::nullopt;
    }
    candidate->fromOrigin = area.DistanceFromOrigin(candidate->at);
    return candidate;
}

int32_t CombatResolver::RequestArea(Unit& attacker, const std::span<const Common::UnitId> targets,
                                    const Common::SkillId skill, const Common::SkillSpec& spec, const SkillArea& area,
                                    const EAreaCooldown cooldown, const Clock::time_point now, const bool isLastHit)
{
    if (attacker.IsDead())
    {
        return 0;
    }

    auto hits = PickTargets(attacker, targets, area);
    TrimToMaxTargets(hits, spec.maxTargets);

    if (hits.empty())
    {
        return 0;
    }
    if (cooldown == EAreaCooldown::UseIfHit &&
        !attacker.Get<CombatComponent>().WLock()->TryUseSkill(skill, now, std::chrono::milliseconds{spec.cooldownMs}))
    {
        return 0;
    }

    const auto from = attacker.GetPosition();
    // 원은 중심에서 밀어낸다(끌기는 중심으로). 시전자 둘레 원은 중심이 곧 시전자다.
    const auto knockFrom = area.shape == Common::ESkillShape::Circle ? area.origin : from;
    std::scoped_lock lock(_pendingMutex);
    for (const auto& hit : hits)
    {
        _pendingHits.push_back(PendingHit{
            .attacker = attacker.GetUnitId(),
            .target = hit.id,
            .skill = skill,
            .damage = spec.damage,
            .applyAt = now,
            .attackerAt = from,
            .targetAt = hit.at,
            .route = hit.route,
            .knockback = KnockbackFor(spec, isLastHit),
            .knockFrom = knockFrom,
        });
    }
    return static_cast<int32_t>(hits.size());
}

void CombatResolver::FireProjectiles(Unit& attacker, const PendingCast& cast, const bool isLastHit,
                                     const Clock::time_point now)
{
    if (attacker.IsDead())
    {
        return;
    }
    const auto& spec = cast.spec;
    const auto base = SkillArea::For(spec, cast.casterAt, cast.aimAt);
    for (uint8_t index = 0; index < spec.count; ++index)
    {
        const float spread = spec.count > 1
            ? spec.spreadDeg * (static_cast<float>(index) / static_cast<float>(spec.count - 1) - kSpreadCenterRatio)
            : 0.0f;
        FireProjectile(attacker, spec, base.Rotated(spread * kDegToRad), isLastHit, now);
    }
}

void CombatResolver::FireProjectile(const Unit& attacker, const Common::SkillSpec& spec, const SkillArea& area,
                                    const bool isLastHit, const Clock::time_point now)
{
    const auto from = attacker.GetPosition();
    auto hits = PickTargets(attacker, CollectAreaTargets(attacker, area, area.origin), area);
    TrimToMaxTargets(hits, spec.maxTargets);
    NotifyLaunch(attacker.GetUnitId(), spec, area, hits);

    std::scoped_lock lock(_pendingMutex);
    for (const auto& hit : hits)
    {
        _pendingHits.push_back(PendingHit{
            .attacker = attacker.GetUnitId(),
            .target = hit.id,
            .skill = spec.id,
            .damage = spec.damage,
            .applyAt = now + FlightTime(spec, hit.fromOrigin),
            .attackerAt = from,
            .targetAt = hit.at,
            .route = hit.route,
            .isProjectile = true,
            .knockback = KnockbackFor(spec, isLastHit),
            .knockFrom = from,
        });
    }
}

void CombatResolver::NotifyLaunch(const Common::UnitId caster, const Common::SkillSpec& spec, const SkillArea& area,
                                  const std::span<const AreaCandidate> hits) const
{
    // 빗나가면 끝까지, 관통이 아니면 처음 맞은 자리에서 멈춘다(둘레가 그리는 길이).
    const bool isStopped = !hits.empty() && spec.maxTargets == 1;
    const float travel = isStopped ? hits.front().fromOrigin : spec.size;
    const Common::Position end{area.origin.x + area.dirX * travel, area.origin.y + area.dirY * travel};
    NotifySkill(caster, Common::Z2CSkillNotify{caster, hits.empty() ? Common::UnitId{} : hits.front().id, spec.id,
                                               Common::ESkillPhase::Launch,
                                               static_cast<int32_t>(FlightTime(spec, travel).count()), area.origin,
                                               end});
}

void CombatResolver::FireChain(Unit& attacker, const PendingCast& cast, const Clock::time_point now)
{
    if (attacker.IsDead())
    {
        return;
    }
    const auto hops = PickChain(attacker, cast);
    const auto from = attacker.GetPosition();
    const auto casterObject = FindContainedObject(attacker);
    std::scoped_lock lock(_pendingMutex);
    auto damage = static_cast<float>(cast.spec.damage);
    for (const auto [step, hit] : std::views::enumerate(hops))
    {
        _pendingHits.push_back(PendingHit{
            .attacker = attacker.GetUnitId(),
            .target = hit.id,
            .skill = cast.spec.id,
            .damage = static_cast<int32_t>(std::lround(damage)),
            .applyAt = now + std::chrono::milliseconds{Common::kChainStepMs * step},
            .attackerAt = from,
            .targetAt = hit.at,
            .route = hit.route,
            .knockback = cast.spec.knockback,
            .knockFrom = from,
            .shouldStopWithCaster = true,
            .casterObject = casterObject,
        });
        damage *= Common::kChainDamageFalloff;
    }
}

Unit::WPtr CombatResolver::FindContainedObject(const Unit& unit) const
{
    const auto self = _zone.Units().FindUnit(unit.GetUnitId());
    return self.get() == &unit ? Unit::WPtr{self} : Unit::WPtr{};
}

std::vector<CombatResolver::AreaCandidate> CombatResolver::PickChain(const Unit& attacker,
                                                                     const PendingCast& cast) const
{
    const auto& spec = cast.spec;
    const auto front = SkillArea::For(spec, cast.casterAt, cast.aimAt);
    // 모든 대상은 시전자에서 사거리 안이다: 그래야 시작 자리 Near 로 다 찾고 닿는 곳 상한(Reach = range)을 지킨다.
    const SkillArea reach{.shape = Common::ESkillShape::Circle, .origin = cast.casterAt, .size = spec.range};
    auto candidates = PickTargets(attacker, CollectAreaTargets(attacker, reach, cast.casterAt), reach);

    // 첫 대상은 앞쪽 부채꼴 안에서 시전자에 가장 가까운 것. 후보는 이미 가까운 순서다.
    auto next = std::ranges::find_if(candidates, [&front](const auto& c) { return front.Contains(c.at, c.slack); });
    std::vector<AreaCandidate> hops;
    while (next != candidates.end() && hops.size() < spec.count)
    {
        hops.push_back(*next);
        candidates.erase(next);
        const auto previous = hops.back().at;
        next = std::ranges::min_element(candidates, {}, [previous](const AreaCandidate& candidate)
        {
            return Distance(previous, candidate.at);
        });
        if (next != candidates.end() && Distance(previous, next->at) > spec.chainRange + next->slack)
        {
            next = candidates.end();
        }
    }
    return hops;
}

void CombatResolver::Lunge(Unit& caster, PendingCast& cast, const Clock::time_point now)
{
    auto& spec = cast.spec;
    const float dx = cast.aimAt.x - cast.casterAt.x;
    const float dy = cast.aimAt.y - cast.casterAt.y;
    const float length = std::hypot(dx, dy);
    if (length <= 0.0f)
    {
        return;
    }
    const float dirX = dx / length;
    const float dirY = dy / length;

    const auto [travel, isTouching] = FindLungeStop(caster, cast.casterAt, dirX, dirY, spec.moveDistance);
    const Common::Position wanted{cast.casterAt.x + dirX * travel, cast.casterAt.y + dirY * travel};
    const auto to = MoveCaster(caster, spec, cast.target, cast.casterAt, wanted, now);
    const float moved = Distance(cast.casterAt, to);
    cast.aimAt = Common::Position{cast.aimAt.x + (to.x - cast.casterAt.x), cast.aimAt.y + (to.y - cast.casterAt.y)};
    cast.casterAt = to;

    // 방패 돌진: 닿는 순간 첫 타격(그리는 이동 구간에서 닿는 거리만큼 간 때). 원래 첫 타격보다 늦으면 그대로.
    if (spec.casterMove == Common::ESkillMove::Charge && isTouching && spec.hitCount > 0)
    {
        const float ratio = spec.moveDistance > 0.0f ? moved / spec.moveDistance : 0.0f;
        const auto contactMs = spec.moveFromMs
            + static_cast<int32_t>(std::lround(ratio * static_cast<float>(spec.moveToMs - spec.moveFromMs)));
        spec.hitTimesMs[0] = std::min(spec.hitTimesMs[0], contactMs);
    }
}

CombatResolver::LungeStop CombatResolver::FindLungeStop(const Unit& caster, const Common::Position from,
                                                        const float dirX, const float dirY,
                                                        const float moveDistance) const
{
    // 이동 거리 + 접촉 거리, 폭 접촉 거리 안에서 가장 앞 것.
    const SkillArea path{.shape = Common::ESkillShape::Line, .origin = from, .dirX = dirX, .dirY = dirY,
                         .size = moveDistance + Common::kLungeContactDistance,
                         .halfWidth = Common::kLungeContactDistance};
    LungeStop stop{.travel = moveDistance, .isTouching = false};
    for (const auto& candidate : PickTargets(caster, CollectAreaTargets(caster, path, from), path))
    {
        const float along = (candidate.at.x - from.x) * dirX + (candidate.at.y - from.y) * dirY;
        if (along > 0.0f && along - Common::kLungeContactDistance < stop.travel)
        {
            stop = LungeStop{.travel = std::max(0.0f, along - Common::kLungeContactDistance), .isTouching = true};
        }
    }
    return stop;
}

Common::Position CombatResolver::MoveCaster(Unit& caster, const Common::SkillSpec& spec, const Common::UnitId target,
                                            const Common::Position from, const Common::Position to,
                                            const Clock::time_point now)
{
    const auto at = ClampIntoZone(_zone.GetDef(), to);
    if (at.x == from.x && at.y == from.y)
    {
        return from;
    }
    // 통지가 옮기기보다 먼저다: 본인이 되보낼 좌표를 받기 전에 다음 틱 이동 통지가 먼저 닿아도 같은 자리다.
    NotifySkill(caster.GetUnitId(), Common::Z2CSkillNotify{caster.GetUnitId(), target, spec.id,
                                                           Common::ESkillPhase::Move, spec.moveToMs, from, at});
    if (caster.IsPlayer())
    {
        caster.Get<MoveComponent>().WLock()->ForcePosition(at, now);
    }
    else
    {
        caster.Get<MoveComponent>().WLock()->Teleport(at.x, at.y);
    }
    return at;
}

void CombatResolver::NotifySkill(const Common::UnitId caster, const Common::Z2CSkillNotify& notify) const
{
    _zone.NotifyNear(caster, notify);
}

void CombatResolver::EnqueueIncoming(const Common::GhostHit& hit)
{
    // 투사체 시간은 판정한 존이 이미 기다렸으므로 다음 Resolve 에서 바로 깎는다.
    std::scoped_lock lock(_pendingMutex);
    _pendingHits.push_back(PendingHit{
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
    ResolveCasts(now);

    // ── 적중 ──
    std::vector<PendingHit> dueHits;
    {
        std::scoped_lock lock(_pendingMutex);
        if (_pendingHits.empty())
        {
            return;
        }

        const auto notYet = std::ranges::stable_partition(_pendingHits, [now](const PendingHit& hit)
        {
            return hit.applyAt <= now;
        });
        dueHits.assign(std::make_move_iterator(_pendingHits.begin()), std::make_move_iterator(notYet.begin()));
        _pendingHits.erase(_pendingHits.begin(), notYet.begin());
    }

    for (const auto& hit : dueHits)
    {
        ResolveHit(hit, now);
    }
}

void CombatResolver::ResolveCasts(const Clock::time_point now)
{
    // ── 시전 ── 쏜 적중은 이 뒤 Resolve 의 적중 단계에서 같은 틱에 들어간다. 잠금 안에서는 버퍼만 바꾸고 처리는 잠금 밖에서 제자리로 한다.
    {
        std::scoped_lock lock(_castMutex);
        _resolvingCasts.swap(_casts);
    }
    auto kept = _resolvingCasts.begin();
    auto cast = _resolvingCasts.begin();
    try
    {
        for (; cast != _resolvingCasts.end(); ++cast)
        {
            if (!TryResolveCast(*cast, now))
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
        // 아직 시전 중·처리 못 한 시전은 되돌린다(버리면 시전 중 표시를 풀 곳이 없다). 던진 시전은 쏘다가 던졌을 수 있어 되돌리지 않고
        // (다시 쏘면 두 번 맞는다) 표시만 한 번 더 푼다 -- 지금은 EndCast 앞의 잠금 예외만 해당하는 방어다.
        // 순서: 끝난 시전을 먼저 빼고 되돌린 뒤 푼다(EndCast 가 던져도 쏜 시전이 다음 틱에 다시 나가지 않게, 잠금 예외는 만들 수 없어 TC 없음).
        const Unit::WPtr thrownCaster = cast->casterObject;
        const Common::SkillId thrownSkill = cast->spec.id;
        _resolvingCasts.erase(kept, std::next(cast));
        RequeueCasts();
        if (const auto caster = thrownCaster.lock())
        {
            caster->Get<CombatComponent>().WLock()->EndCast(thrownSkill);
        }
        throw;
    }
    _resolvingCasts.erase(kept, _resolvingCasts.end());
    RequeueCasts();
}

void CombatResolver::ResolveHit(const PendingHit& hit, const Clock::time_point now)
{
    if (hit.shouldStopWithCaster)
    {
        const auto caster = hit.casterObject.lock();
        if (!caster || _zone.Units().FindUnit(hit.attacker) != caster || caster->IsDead() ||
            caster->IsCrossingZone())
        {
            return;
        }
    }
    if (hit.route == PendingHit::ERoute::Outgoing)
    {
        _zone.ForwardHit(hit);
        return;
    }

    // 판정과 적용 사이에 대상이 떠났을 수 있다. Incoming 대상이 없거나 존 이동 중이면 새 주인 존으로 넘기지 않고 버린다.
    const auto target = _zone.Units().FindUnit(hit.target);
    auto* const combat = target && !target->IsCrossingZone() ? target->Find<CombatComponent>() : nullptr;
    if (combat == nullptr)
    {
        if (hit.route == PendingHit::ERoute::Incoming)
        {
            ++_incoming.dropped;
        }
        return;
    }

    // 공격자가 죽어 있으면 버린다(서로 죽이는 공격은 먼저 적용된 쪽만). 투사체·존을 떠난 공격자·Incoming 은 보지 않는다 --
    // 경계에서는 서로 동시에 죽을 수 있다(재현: BoundaryCombatTest.BothSidesCanKillEachOtherInTheSameExchange).
    if (const auto attacker = hit.route == PendingHit::ERoute::Local && !hit.isProjectile
            ? _zone.Units().FindUnit(hit.attacker)
            : nullptr;
        attacker && attacker->IsDead())
    {
        return;
    }

    // 반사 처치(Docs/farming.html). Incoming 은 공격자가 다른 존에 있어(같은 프로세스 안 옆 존이어도) 죽일 수 없어 평소대로 깎는다.
    // 생존과 반사 상태는 한 잠금으로 본다: 같은 Resolve 의 앞선 적중으로 쓰러졌으면 반사하지 않는다.
    if (hit.route == PendingHit::ERoute::Local && target->IsPlayer())
    {
        if (const auto reflect = combat->RLock()->GetReflectView(now))
        {
            if (const auto attacker = _zone.Units().FindUnit(hit.attacker);
                attacker && attacker->GetType() == Unit::EType::Monster && !attacker->IsDead())
            {
                ReflectKill(*target, *attacker, hit, reflect->skill, reflect->hp, now);
                return;
            }
        }
    }

    // 훈련장 안 플레이어는 허수아비처럼 쓰러지지 않는다. 깎는 지금의 대상 위치로 본다(위치 칸을 전투 칸 잠금 밖에서 먼저 읽는다).
    const bool isImmortalHere = target->IsPlayer() && _zone.IsInTrainingArea(target->GetPosition());
    const auto result = combat->WLock()->TakeDamage(hit.damage, now, isImmortalHere);
    if (hit.route == PendingHit::ERoute::Incoming)
    {
        ++(result ? _incoming.applied : _incoming.dropped);
    }
    if (!result)
    {
        return;
    }

    if (auto* const ai = target->Find<MonsterAiComponent>())
    {
        ai->WLock()->OnAttacked(hit.attacker);
    }

    // 회피로 막은 한 방도 피해 0 으로 알린다(둘레는 휘두른 것을 본다). 밀지도 않는다.
    if (result->isDodged)
    {
        ++_dodgedHits;
    }
    const auto knockTo = result->isKilled || result->isDodged ? hit.targetAt : KnockBack(*target, hit, now);
    _zone.NotifyAttack(Common::Z2CAttackNotify{.attacker = hit.attacker, .target = hit.target, .skill = hit.skill,
                                               .damage = result->damage, .targetHp = result->hpAfter,
                                               .attackerAt = hit.attackerAt, .targetAt = hit.targetAt,
                                               .knockTo = knockTo},
                       result->isKilled);

    if (result->isKilled)
    {
        OnKilled(*target, hit.attacker, hit.skill, hit.route, false, now);
    }
}

Common::Position CombatResolver::KnockBack(Unit& target, const PendingHit& hit, const Clock::time_point now) const
{
    // Incoming 은 공격자 위치가 다른 존 판정 때 값이라 이 존에서 방향을 다시 잡지 않는다. 보스·허수아비는 자리를 지킨다.
    auto* const ai = target.Find<MonsterAiComponent>();
    if (hit.knockback == 0.0f || hit.route != PendingHit::ERoute::Local || (ai == nullptr && !target.IsPlayer()))
    {
        return hit.targetAt;
    }
    if (ai != nullptr)
    {
        if (const auto kind = (*ai)->GetSpec().ai; kind == EMonsterAi::Boss || kind == EMonsterAi::Dummy)
        {
            return hit.targetAt;
        }
    }

    const auto from = target.GetPosition();
    const auto dx = from.x - hit.knockFrom.x;
    const auto dy = from.y - hit.knockFrom.y;
    const auto distance = std::hypot(dx, dy);
    // 밀 방향을 못 정하면 밀지 않는다. 알림의 knockTo == targetAt 이면 클라이언트는 밀린 것으로 보지 않는다.
    if (distance < kMinKnockDirectionDistance)
    {
        return hit.targetAt;
    }

    // 끌어당기기는 기준(공격자·원 중심)을 지나쳐 뒤로 넘어가지 않게 이만큼 앞에서 멈춘다.
    constexpr float kPullStopGap = 3.0f;
    const auto move = hit.knockback > 0.0f ? hit.knockback
                                           : -std::min(-hit.knockback, std::max(0.0f, distance - kPullStopGap));
    const auto to = ClampIntoZone(_zone.GetDef(),
                                  Common::Position{from.x + dx / distance * move, from.y + dy / distance * move});
    // 실제로 옮기지 않은 넉백(이미 3 안의 끌기, 존 끝에서 바깥으로 밀기)은 위치 보정을 걸지 않는다.
    // 걸면 클라이언트는 자리가 그대로라 되보내지 않고, 서버는 그 플레이어의 이동을 1초 동안 버린다(리뷰 G1).
    if (to.x == from.x && to.y == from.y)
    {
        return hit.targetAt;
    }

    if (ai == nullptr)
    {
        // 플레이어: 이미 날아오는 자기 이동은 옛 자리 기준이라, 클라이언트가 이 자리를 되보낼 때까지 버린다.
        target.Get<MoveComponent>().WLock()->ForcePosition(to, now);
        return to;
    }
    target.Get<MoveComponent>().WLock()->Teleport(to.x, to.y);
    ai->WLock()->OnKnockedBack(kKnockedPauseSeconds);
    return to;
}

void CombatResolver::OnKilled(const Unit& target, const Common::UnitId killer, const Common::SkillId skill,
                              const PendingHit::ERoute route, const bool isReflectKill, const Clock::time_point now)
{
    _zone.Perf().AddKill();
    LOG.Info(ELogCategory::Zone, "유닛 사망")
        .KV("Zone", _zone.GetZoneId()).KV("Attacker", killer).KV("Target", target.GetUnitId())
        .KV("Skill", skill.Value()).KV("Reflect", isReflectKill);

    // 같은 TICK 스레드라 스포너들을 바로 부른다.
    if (target.GetType() == Unit::EType::Monster)
    {
        _zone.Spawner().OnKilled(target.GetUnitId(), now);
        const auto& spec = static_cast<const Monster&>(target).GetSpec();
        auto loots = _zone.Loots().Drop(spec, target.GetPosition(), now);
        _zone.OfferKillLoot(killer, route, isReflectKill, std::move(loots), spec.exp);
    }
}

void CombatResolver::ReflectKill(const Unit& player, Unit& monster, const PendingHit& hit,
                                 const Common::SkillId reflectSkill, const int32_t playerHp,
                                 const Clock::time_point now)
{
    ++_reflectKills;

    // 막은 한 방도 피해 0 으로 알린다(둘레는 몬스터가 휘두른 것을 본다). HP 는 반사를 확인한 그 시점 값이다.
    _zone.NotifyAttack(Common::Z2CAttackNotify{.attacker = hit.attacker, .target = hit.target, .skill = hit.skill,
                                               .damage = 0, .targetHp = playerHp,
                                               .attackerAt = hit.attackerAt, .targetAt = hit.targetAt,
                                               .knockTo = hit.targetAt},
                       false);

    // TakeDamage 가 남은 만큼만 깎는다. 죽지 않는 테스트 몹은 다시 차서 죽지 않는다.
    const auto result = monster.Get<CombatComponent>().WLock()->TakeDamage(std::numeric_limits<int32_t>::max(), now);
    if (!result)
    {
        return;
    }
    const auto monsterAt = monster.GetPosition();
    _zone.NotifyAttack(Common::Z2CAttackNotify{.attacker = player.GetUnitId(), .target = monster.GetUnitId(),
                                               .skill = reflectSkill, .damage = result->damage,
                                               .targetHp = result->hpAfter, .attackerAt = player.GetPosition(),
                                               .targetAt = monsterAt, .knockTo = monsterAt},
                       result->isKilled);
    if (result->isKilled)
    {
        OnKilled(monster, player.GetUnitId(), reflectSkill, PendingHit::ERoute::Local, true, now);
    }
}

void CombatResolver::RequeueCasts()
{
    if (!_resolvingCasts.empty())
    {
        // 그사이 들어온 새 시전보다 앞에(시작 순서대로).
        std::scoped_lock lock(_castMutex);
        _casts.insert(_casts.begin(), std::make_move_iterator(_resolvingCasts.begin()),
                      std::make_move_iterator(_resolvingCasts.end()));
    }
    _resolvingCasts.clear();
}

bool CombatResolver::TryResolveCast(PendingCast& cast, const Clock::time_point now)
{
    // 떠났거나 같은 id 의 다른 객체로 바뀌었으면 알리지 않고 버린다: 떠난 시전자는 둘레가 없고, 새 객체의 시전 중 표시는 건드리지 않는다.
    const auto caster = cast.casterObject.lock();
    if (!caster || _zone.Units().FindUnit(cast.caster) != caster)
    {
        ++_castsCanceled;
        return true;
    }

    // 움직임은 시전 동안만 취소다: 동작이 시작된 뒤의 조준은 이미 고정이다. 쓰러짐·존 이동은 남은 타격도 멈춘다.
    const bool hasCasterMoved =
        !cast.isSwinging && Distance(caster->GetPosition(), cast.casterAt) > Common::kCastMoveTolerance;
    if (caster->IsDead() || caster->IsCrossingZone() || hasCasterMoved)
    {
        CancelCast(*caster, cast);
        return true;
    }
    if (!cast.isSwinging)
    {
        if (cast.castEndAt > now)
        {
            return false;
        }
        cast.isSwinging = true;
        NotifySwing(cast);
    }
    return TryFireDueHits(*caster, cast, now);
}

void CombatResolver::CancelCast(Unit& caster, const PendingCast& cast)
{
    // 쿨다운은 돌려주지 않는다(시전을 시작한 순간 썼다).
    ++_castsCanceled;
    caster.Get<CombatComponent>().WLock()->EndCast(cast.spec.id);
    NotifySkill(cast.caster, Common::Z2CSkillNotify{cast.caster, cast.target, cast.spec.id,
                                                    Common::ESkillPhase::CastCancel, 0, cast.casterAt, cast.aimAt});
}

bool CombatResolver::TryFireDueHits(Unit& caster, PendingCast& cast, const Clock::time_point now)
{
    const auto& spec = cast.spec;
    while (cast.nextHit < spec.HitCount() && cast.castEndAt + HitOffset(spec, cast.nextHit) <= now)
    {
        ++cast.nextHit;
        Fire(caster, cast, cast.nextHit == spec.HitCount(), now);
    }
    if (cast.nextHit < spec.HitCount())
    {
        return false;
    }
    ++_castsFired;
    caster.Get<CombatComponent>().WLock()->EndCast(spec.id);
    return true;
}

void CombatResolver::NotifySwing(const PendingCast& cast) const
{
    if (const auto firstHit = cast.spec.HitTimeMs(0); firstHit > 0)
    {
        const auto phase = Common::ESkillPhase::Swing;
        NotifySkill(cast.caster, Common::Z2CSkillNotify{cast.caster, cast.target, cast.spec.id, phase, firstHit,
                                                        cast.casterAt, cast.aimAt});
    }
}

size_t CombatResolver::GetPendingCount() const
{
    std::scoped_lock lock(_pendingMutex);
    return _pendingHits.size();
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
