#include "pch.h"
#include "Monster/MonsterAiComponent.h"

#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Unit/Unit.h"
#include "Zone/Zone.h"

namespace
{
    [[nodiscard]] float Distance(const Common::Position a, const Common::Position b) noexcept
    {
        return std::hypot(b.x - a.x, b.y - a.y);
    }

    // to 쪽으로 최대 maxStep 만큼, to 에서 stopAt 거리 앞에서 멈춘다.
    [[nodiscard]] Common::Position StepToward(const Common::Position from, const Common::Position to,
                                              const float maxStep, const float stopAt) noexcept
    {
        const float distance = Distance(from, to);
        const float step = std::min(maxStep, distance - stopAt);
        if (step <= 0.0f || distance <= 0.0f)
        {
            return from;
        }
        const float ratio = step / distance;
        return Common::Position{from.x + (to.x - from.x) * ratio, from.y + (to.y - from.y) * ratio};
    }

    // 집에 "닿았다"로 보는 거리. 0 으로 두면 부동소수 오차로 영영 도착하지 못한다.
    constexpr float kHomeTolerance = 0.5f;

    // 추격은 사거리 끝이 아니라 조금 안쪽에서 멈춘다 -- 대상이 조금만 움직여도 사거리 밖이 되지 않게.
    constexpr float kChaseStopRatio = 0.8f;
}

struct MonsterAiComponent::Context
{
    MonsterAiComponent& ai;
    IMonsterWorld& world;
    const Senses& senses;
    EMonsterActivity activity{EMonsterActivity::Idle};
    IMonsterWorld::TargetView target{};

    [[nodiscard]] float MaxStep() const noexcept { return ai._spec.speed * senses.deltaSeconds; }
};

namespace
{
    // AI 가 보는 세계를 존 위에 잇는다. 틱 한 번 동안만 산다.
    //
    // **병렬 틱 안이다.** 격자는 이 동안 아무도 쓰지 않고(쓰기는 틱이 끝난 뒤), 남의 유닛은 칸(이동·전투)을 잠깐씩
    // 읽기만 한다. 공격은 판정(1단계)까지만 하고 HP 는 틱이 끝난 뒤 CombatResolver 가 깎는다.
    class ZoneMonsterWorld final : public IMonsterWorld
    {
    public:
        ZoneMonsterWorld(Zone& zone, Unit& self, const CombatComponent::Clock::time_point now) noexcept
            : _zone(zone)
            , _self(self)
            , _now(now)
        {
        }

        [[nodiscard]] std::optional<TargetView> FindTarget(const Common::UnitId target) const override
        {
            // 몬스터는 플레이어만 쫓는다. 존 이동 중인 사람은 곧 사라지므로 놓아 준다.
            const auto unit = _zone.Units().FindUnit(target);
            if (!unit || !unit->IsPlayer() || unit->IsCrossingZone())
            {
                return std::nullopt;
            }
            return TargetView{unit->GetPosition(), !unit->IsDead()};
        }

        [[nodiscard]] std::optional<Common::UnitId> FindNearestPlayer(const Common::Position from,
                                                                    const float radius) const override
        {
            // 둘레 3x3 칸 밖은 어그로 반경(12)보다 멀어서 볼 필요가 없다.
            const auto nearUnits = _zone.Aoi()->Near(_self.GetUnitId());

            std::optional<Common::UnitId> best;
            float bestDistance = radius;
            for (const auto& unit : nearUnits)
            {
                if (!unit->IsPlayer() || unit->IsCrossingZone() || unit->IsDead())
                {
                    continue;
                }
                const auto position = unit->GetPosition();
                if (const float distance = std::hypot(position.x - from.x, position.y - from.y); distance <= bestDistance)
                {
                    bestDistance = distance;
                    best = unit->GetUnitId();
                }
            }
            return best;
        }

        bool Attack(const Common::UnitId target, const Common::SkillId skill, const Common::SkillSpec& spec) override
        {
            return _zone.Combat().Request(_self, target, skill, spec, _now).has_value();
        }

        [[nodiscard]] bool IsSkillReady(const Common::SkillSpec& spec) const override
        {
            return _self.Get<CombatComponent>()->IsSkillReady(spec.id, _now);
        }

        int32_t AttackArea(const Common::SkillSpec& spec) override
        {
            // 둘레에 맞을 사람이 있을 때만 쓴다. 대상 찾기는 전투 처리기와 같은 길(시전자 Near, 이 존 플레이어만)이다.
            const auto area = SkillArea::For(spec, _self.GetPosition(), _self.GetPosition());
            const auto inside = static_cast<int32_t>(_zone.Combat().CollectAreaTargets(_self, area).size());
            if (inside == 0 || !_zone.Combat().RequestSkill(_self, Common::UnitId{}, spec, _now))
            {
                return 0;
            }
            return inside;
        }

        void CallForHelp(const Common::UnitId target, const float radius) override
        {
            // 같은 종류(variant = monsters.csv id)의 산 몬스터만. 적용은 틱이 끝난 뒤(Zone::ApplyAssists).
            const auto self = _self.GetPosition();
            // 목록을 먼저 받는다 -- 범위 for 의 범위 식에서 잠그면 C++23(P2718)에선 루프 끝까지 격자를 쥔다.
            const auto nearUnits = _zone.Aoi()->Near(_self.GetUnitId());
            for (const auto& unit : nearUnits)
            {
                // Near 는 자기를 포함한다 -- 자기는 이미 대상이 있어 부름을 버리지만, 잠금 한 번을 아끼려고 건너뛴다.
                if (unit.get() == &_self || unit->GetType() != Unit::EType::Monster || unit->GetVariant() != _self.GetVariant() ||
                    unit->IsDead())
                {
                    continue;
                }
                const auto at = unit->GetPosition();
                if (std::hypot(at.x - self.x, at.y - self.y) <= radius)
                {
                    _zone.RequestAssist(unit->GetUnitId(), target);
                }
            }
        }

        void MoveTo(const Common::Position position) override
        {
            // 존 밖으로 나가지 않는다 -- 몬스터는 존 이동이 없다. 줄(leash) 안이라 보통은 걸리지 않는다.
            const auto& def = _zone.GetDef();
            constexpr float kEdge = 0.01f;
            const Common::Position clamped{std::clamp(position.x, def.xMin, def.xMax - kEdge),
                                           std::clamp(position.y, def.yMin, def.yMax - kEdge)};

            // 통지는 틱 끝에 플레이어 이동과 같은 통에 모여 나간다(Zone::UpdateAoi).
            _self.Get<MoveComponent>().WLock()->Teleport(clamped.x, clamped.y);
        }

    private:
        Zone& _zone;
        Unit& _self;
        const CombatComponent::Clock::time_point _now;
    };
}

void MonsterAiComponent::OnTick(Unit& owner, const UnitTickContext& context)
{
    if (context.zone == nullptr)
    {
        return;
    }

    ZoneMonsterWorld world(*context.zone, owner, context.now);
    const auto state = owner.Get<CombatComponent>()->GetStateView();   // 잠금 한 번
    const Senses senses{owner.GetPosition(), state.hp.IsDead(), context.deltaSeconds, state.hp.Ratio(), state.casting};

    const auto activity = Tick(world, senses);
    if (activity != _lastActivity)
    {
        LOG.Debug(ELogCategory::Zone, "몬스터 행동 바뀜")
            .KV("Zone", context.zone->GetZoneId()).KV("UnitId", owner.GetUnitId())
            .KV("From", std::to_underlying(_lastActivity)).KV("To", std::to_underlying(activity))
            .KV("Target", _target);
        _lastActivity = activity;
    }
}

EMonsterActivity MonsterAiComponent::Tick(IMonsterWorld& world, const Senses& senses)
{
    Context context{*this, world, senses};
    TreeFor(_spec.ai)(context);
    return context.activity;
}

namespace
{
    // pack: 부르는 반경. 시야 Near(3x3, 칸 25)보다 안쪽이라 Near() 로 찾으면 된다.
    constexpr float kPackCallRadius = 20.0f;

    // ranged: 대상이 사거리의 이 비율보다 가까우면 물러난다.
    constexpr float kRangedKeepAwayRatio = 0.5f;

    // coward: HP 가 이 비율 이하가 되면 이만큼 도망친다(한 생에 한 번). 도망은 평소보다 빠르다.
    constexpr float kFleeHpRatio = 0.3f;
    constexpr float kFleeSeconds = 3.0f;
    constexpr float kFleeSpeedRatio = 1.3f;

    // patrol: 집 둘레 사각형의 반 변, 순찰 속도 비율.
    constexpr float kPatrolHalfSize = 12.0f;
    constexpr float kPatrolSpeedRatio = 0.5f;
    constexpr std::array<std::pair<float, float>, 4> kPatrolCorners{{{1.0f, 1.0f}, {-1.0f, 1.0f}, {-1.0f, -1.0f}, {1.0f, -1.0f}}};

    // boss: HP 가 이 비율 이하면 광폭화(기본 공격 쿨다운 x0.6, 피해 x1.5), 광폭화 중에는 광역 기술(monsters.csv area_skill -> skills.csv,
    // 지금 boss_slam: 반경 8, 시전 1초, 6초마다, 피해 25). 광역 수치는 광폭화로 바뀌지 않는다.
    constexpr float kEnrageHpRatio = 0.5f;
    constexpr float kEnrageCooldownRatio = 0.6f;
    constexpr float kEnrageDamageRatio = 1.5f;

    // 물러나기(ranged)·도망(coward)은 줄(leash)의 이 비율 안에서만 -- 밖으로 가면 줄이 끊겨 싸움을 버리고 집으로 가 버린다.
    // 끝에 닿으면 그 자리에서 버틴다.
    constexpr float kRetreatLeashRatio = 0.8f;

    // from 에서 away 반대쪽으로 maxStep 만큼.
    [[nodiscard]] Common::Position StepAway(const Common::Position from, const Common::Position away, const float maxStep) noexcept
    {
        const float dx = from.x - away.x;
        const float dy = from.y - away.y;
        const float distance = std::hypot(dx, dy);
        if (distance <= 0.0f)
        {
            return Common::Position{from.x + maxStep, from.y};   // 겹쳐 있으면 아무 쪽으로나
        }
        return Common::Position{from.x + dx / distance * maxStep, from.y + dy / distance * maxStep};
    }
}

const Bt::Node<MonsterAiComponent::Context>& MonsterAiComponent::TreeFor(const EMonsterAi ai)
{
    using Bt::EStatus;
    using Node = Bt::Node<Context>;

    // 방식마다 트리 하나. 트리는 상태가 없어(상태는 컴포넌트에) 같은 방식의 모든 몬스터가 한 벌을 같이 쓴다.
    // 함수 안 static 이라 첫 호출 때 한 번만 만든다.
    static const auto s_trees = []
    {
        // ── 죽음 ──
        const Node isDead = Bt::Condition<Context>([](const Context& c) { return c.senses.dead; });
        const Node stayDead = [](Context& c)
        {
            c.activity = EMonsterActivity::Dead;
            return EStatus::Running;
        };

        // ── 대상 ──
        // 지금 대상이 살아 있으면 그대로, 없으면 때린 사람 > 동료의 부름 > 주변에서 가장 가까운 플레이어.
        // pack 은 대상을 **스스로 새로** 잡은 순간 주변 같은 종류를 부른다(같은 대상을 쫓는 동안·부름으로 잡은 대상은 다시 부르지 않는다).
        const Node keepOrFindTarget = [](Context& c)
        {
            auto& ai = c.ai;
            if (ai._returning)
            {
                // 돌아가는 동안 맞은 것은 버린다 -- 집에 닿은 뒤에 예전 원한으로 다시 뛰쳐나가지 않게.
                ai._aggro = {};
                ai._called = {};
                return EStatus::Failure;
            }

            const auto tryTake = [&c](const Common::UnitId candidate)
            {
                if (candidate.IsValid())
                {
                    if (const auto view = c.world.FindTarget(candidate); view && view->alive)
                    {
                        c.ai._target = candidate;
                        c.target = *view;
                        return true;
                    }
                }
                return false;
            };

            if (tryTake(ai._target))
            {
                return EStatus::Success;
            }
            ai._target = {};
            ai._fleeLeft = 0.0f;   // 도망은 그 대상과의 싸움 안에서만. 다음 싸움으로 넘기지 않는다

            // 가장 가까운 플레이어는 한 번만 묻는다 -- 병렬 틱이라 두 번 물으면 그 사이 떠나 빈 답이 올 수 있다.
            const auto tryNearest = [&c, &tryTake]
            {
                const auto nearest = c.world.FindNearestPlayer(c.senses.self, c.ai._spec.aggroRadius);
                return nearest && tryTake(*nearest);
            };
            // 맞은 사람 > 부름 > 주변. 부름으로 잡은 대상은 다시 부르지 않는다(부름이 반경을 넘어 줄줄이 퍼지지 않게).
            const auto callPack = [&c]
            {
                if (c.ai._spec.ai == EMonsterAi::Pack)
                {
                    c.world.CallForHelp(c.ai._target, kPackCallRadius);
                }
            };
            if (tryTake(std::exchange(ai._aggro, {})))
            {
                ai._called = {};
                callPack();
                return EStatus::Success;
            }
            if (tryTake(std::exchange(ai._called, {})))
            {
                return EStatus::Success;
            }
            if (tryNearest())
            {
                callPack();
                return EStatus::Success;
            }
            return EStatus::Failure;
        };

        const Node withinLeash = [](Context& c)
        {
            if (Distance(c.senses.self, c.ai._home) <= c.ai._spec.leashRadius)
            {
                return EStatus::Success;
            }
            c.ai._target = {};
            c.ai._returning = true;
            return EStatus::Failure;
        };

        // ── 공격·추격 ──
        const Node inAttackRange = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.target.position) <= c.ai._spec.bite.range;
        });

        // 쿨다운 중이면 존이 거절한다 -- 그래도 이번 틱엔 "공격 중"이다(제자리에서 기다린다).
        const auto attackWith = [](const Common::SkillId skill)
        {
            return Node{[skill](Context& c)
            {
                auto spec = c.ai._spec.bite;
                if (c.ai._enraged)
                {
                    spec.cooldownMs = static_cast<int64_t>(static_cast<float>(spec.cooldownMs) * kEnrageCooldownRatio);
                    spec.damage = static_cast<int32_t>(static_cast<float>(spec.damage) * kEnrageDamageRatio);
                }
                c.world.Attack(c.ai._target, skill, spec);
                c.activity = EMonsterActivity::Attack;
                return EStatus::Running;
            }};
        };
        const Node chase = [](Context& c)
        {
            c.world.MoveTo(StepToward(c.senses.self, c.target.position, c.MaxStep(),
                                      c.ai._spec.bite.range * kChaseStopRatio));
            c.activity = EMonsterActivity::Chase;
            return EStatus::Running;
        };
        const Node meleeFight = Bt::Selector<Context>(Bt::Sequence<Context>(inAttackRange, attackWith(Common::kMonsterAttackSkill)), chase);

        // ranged: 너무 붙으면 물러나면서 쏜다(사거리 안이라 쿨다운만 맞으면 맞는다). 줄 끝에서는 물러나지 않고 쏜다.
        const Node tooClose = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.target.position) < c.ai._spec.bite.range * kRangedKeepAwayRatio;
        });
        const Node backAway = [](Context& c)
        {
            const auto next = StepAway(c.senses.self, c.target.position, c.MaxStep());
            if (Distance(next, c.ai._home) <= c.ai._spec.leashRadius * kRetreatLeashRatio)
            {
                c.world.MoveTo(next);
            }
            c.world.Attack(c.ai._target, Common::kMonsterAttackSkill, c.ai._spec.bite);
            c.activity = EMonsterActivity::Attack;
            return EStatus::Running;
        };
        const Node rangedFight = Bt::Selector<Context>(Bt::Sequence<Context>(tooClose, backAway),
                                                       Bt::Sequence<Context>(inAttackRange, attackWith(Common::kMonsterAttackSkill)), chase);

        // coward: HP 가 낮아지면 한 번, 정해진 시간 동안 대상 반대쪽으로 뛴다. 끝나면 다시 싸운다(막다른 반격).
        const Node shouldFlee = [](Context& c)
        {
            auto& ai = c.ai;
            if (ai._fleeLeft <= 0.0f && !ai._fled && c.senses.hpRatio <= kFleeHpRatio)
            {
                ai._fled = true;
                ai._fleeLeft = kFleeSeconds;
            }
            return ai._fleeLeft > 0.0f ? EStatus::Success : EStatus::Failure;
        };
        const Node flee = [](Context& c)
        {
            const auto next = StepAway(c.senses.self, c.target.position, c.MaxStep() * kFleeSpeedRatio);
            if (Distance(next, c.ai._home) <= c.ai._spec.leashRadius * kRetreatLeashRatio)
            {
                c.world.MoveTo(next);
            }
            c.ai._fleeLeft -= c.senses.deltaSeconds;
            c.activity = EMonsterActivity::Flee;
            return EStatus::Running;
        };
        const Node cowardFight = Bt::Selector<Context>(Bt::Sequence<Context>(shouldFlee, flee), meleeFight);

        // boss: HP 가 절반 아래로 내려가면 광폭화(되돌리지 않는다). 광폭화 중엔 광역 기술이 먼저고, 쿨다운이거나 둘레에
        // 아무도 없으면 평소 공격(광폭화 수치)으로 넘어간다. 시전 중에는 움직이지도 때리지도 않고 기다린다(움직이면 취소된다).
        const Node holdCast = [](Context& c)
        {
            if (!c.senses.casting)
            {
                return EStatus::Failure;
            }
            c.activity = EMonsterActivity::Slam;
            return EStatus::Running;
        };
        const Node checkEnrage = [](Context& c)
        {
            if (!c.ai._enraged && c.senses.hpRatio <= kEnrageHpRatio)
            {
                c.ai._enraged = true;
            }
            return EStatus::Failure;   // 표시만 하고 다음 가지로
        };
        const Node slam = [](Context& c)
        {
            // 쿨다운을 먼저 본다 -- 쿨다운 중이면 둘레를 뒤지지 않고 바로 평소 공격으로(리뷰 C1-08, 사용자 결정 #10).
            const auto& spec = c.ai._spec.areaSkill;
            if (!c.ai._enraged || !spec.id.IsValid() || !c.world.IsSkillReady(spec))
            {
                return EStatus::Failure;
            }
            if (c.world.AttackArea(spec) == 0)
            {
                return EStatus::Failure;
            }
            c.activity = EMonsterActivity::Slam;
            return EStatus::Running;
        };
        const Node bossFight = Bt::Selector<Context>(holdCast, checkEnrage, slam, meleeFight);

        // ── 귀환·순찰·대기 ──
        const Node awayFromHome = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.ai._home) > kHomeTolerance;
        });
        const Node isReturning = Bt::Condition<Context>([](const Context& c) { return c.ai._returning; });
        const Node returnHome = [](Context& c)
        {
            const auto next = StepToward(c.senses.self, c.ai._home, c.MaxStep(), 0.0f);
            c.world.MoveTo(next);
            if (Distance(next, c.ai._home) <= kHomeTolerance)
            {
                c.ai._returning = false;
            }
            c.activity = EMonsterActivity::Return;
            return EStatus::Running;
        };
        const Node idle = [](Context& c)
        {
            c.ai._returning = false;
            c.activity = EMonsterActivity::Idle;
            return EStatus::Running;
        };
        const Node patrol = [](Context& c)
        {
            auto& ai = c.ai;
            const auto [cx, cy] = kPatrolCorners[ai._waypoint % kPatrolCorners.size()];
            const Common::Position corner{ai._home.x + cx * kPatrolHalfSize, ai._home.y + cy * kPatrolHalfSize};
            const auto next = StepToward(c.senses.self, corner, c.MaxStep() * kPatrolSpeedRatio, 0.0f);
            c.world.MoveTo(next);
            if (Distance(next, corner) <= kHomeTolerance)
            {
                ai._waypoint = (ai._waypoint + 1) % kPatrolCorners.size();
            }
            c.activity = EMonsterActivity::Patrol;
            return EStatus::Running;
        };

        // 공통 뼈대: 죽음 -> 싸움(대상·줄 안) -> 귀환 -> 대기. 방식마다 "싸움"과 "쉴 때"만 다르다.
        const auto build = [&](const Node& fight, const Node& rest)
        {
            return Bt::Selector<Context>(
                Bt::Sequence<Context>(isDead, stayDead),
                Bt::Sequence<Context>(keepOrFindTarget, withinLeash, fight),
                rest);
        };
        const Node homeThenIdle = Bt::Selector<Context>(Bt::Sequence<Context>(awayFromHome, returnHome), idle);
        // 순찰은 늘 집에서 떨어져 있으므로 "줄이 끊겨 돌아가는 중"일 때만 집으로 가고, 그 밖엔 순찰을 잇는다.
        const Node homeThenPatrol = Bt::Selector<Context>(Bt::Sequence<Context>(isReturning, returnHome), patrol);

        // 테스트 몹: 죽음(생기지 않지만 뼈대 그대로) 아니면 늘 제자리 대기. 맞아도 원한을 들지 않는다.
        const Node stand = [](Context& c)
        {
            c.ai._aggro = {};
            c.ai._called = {};
            c.ai._target = {};
            c.activity = EMonsterActivity::Idle;
            return EStatus::Running;
        };

        std::array<Node, 7> trees{};
        trees[std::to_underlying(EMonsterAi::Dummy)] = Bt::Selector<Context>(Bt::Sequence<Context>(isDead, stayDead), stand);
        trees[std::to_underlying(EMonsterAi::Melee)] = build(meleeFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Ranged)] = build(rangedFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Coward)] = build(cowardFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Pack)] = build(meleeFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Patrol)] = build(meleeFight, homeThenPatrol);
        trees[std::to_underlying(EMonsterAi::Boss)] = build(bossFight, homeThenIdle);
        return trees;
    }();
    return s_trees.at(std::to_underlying(ai));
}
