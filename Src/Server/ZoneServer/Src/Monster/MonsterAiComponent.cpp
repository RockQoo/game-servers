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

    // 0 으로 두면 부동소수 오차로 집에 영영 도착하지 못한다.
    constexpr float kHomeTolerance = 0.5f;

    // 사거리 끝이 아니라 안쪽에서 멈춘다: 대상이 조금만 움직여도 사거리 밖이 되지 않게.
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
    // 병렬 틱 안이다: 격자는 이 동안 아무도 쓰지 않고(쓰기는 틱 뒤), 남의 유닛은 칸(이동·전투)을 잠깐씩 읽기만 한다.
    // 공격은 판정(1단계)까지만, HP 는 틱 뒤 CombatResolver 가 깎는다.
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
            // 존 이동 중인 사람은 곧 사라지므로 놓아 준다.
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
            // 3x3 칸 밖은 어그로 반경(12)보다 멀다.
            // Near() 로 받지 않는다: 몬스터마다 틱마다 둘레 전부를 shared_ptr 로 복사하면 워커끼리 같은 control block 을
            // 두드려 병렬 틱이 직렬보다 CPU 를 몇 배 쓴다(자세히: Docs/thread-tuning.html). 격자 잠금 안에서는 종류(불변)만 보고
            // 플레이어만 raw 포인터로 모은다 -- 병렬 틱 동안 격자는 바뀌지 않고 유닛은 틱 끝까지 산다(UnitContainer 지연 파괴).
            thread_local std::vector<const Unit*> t_nearPlayers;
            t_nearPlayers.clear();
            _zone.Aoi()->ForEachNear(_self.GetUnitId(), [](const Unit& unit)
            {
                if (unit.IsPlayer())
                {
                    t_nearPlayers.push_back(&unit);
                }
            });

            // 거리를 먼저 본다: 어그로 밖 플레이어는 칸을 하나도 잠그지 않는다(위치는 원자값 사본, 전투 칸은 반경 안일 때만).
            std::optional<Common::UnitId> best;
            float bestDistance = radius;
            for (const Unit* const unit : t_nearPlayers)
            {
                if (unit->IsCrossingZone())
                {
                    continue;
                }
                const auto position = unit->GetPositionUnlocked();
                if (const float distance = std::hypot(position.x - from.x, position.y - from.y);
                    distance <= bestDistance && !unit->IsDead())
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
            // 대상 찾기는 전투 처리기와 같은 길(시전자 Near, 이 존 플레이어만)이다.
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
            const auto self = _self.GetPosition();
            // 목록을 먼저 받는다: 범위 for 의 범위 식에서 잠그면 C++23(P2718)에선 루프 끝까지 격자를 쥔다.
            const auto nearUnits = _zone.Aoi()->Near(_self.GetUnitId());
            for (const auto& unit : nearUnits)
            {
                // 자기는 대상이 있어 어차피 부름을 버리지만 잠금 한 번을 아끼려고 건너뛴다.
                if (unit.get() == &_self || unit->GetType() != Unit::EType::Monster
                    || unit->GetVariant() != _self.GetVariant() || unit->IsDead())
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
            // 몬스터는 존 이동이 없다. 줄(leash) 안이라 보통은 걸리지 않는다.
            const auto& def = _zone.GetDef();
            constexpr float kEdge = 0.01f;
            const Common::Position clamped{std::clamp(position.x, def.xMin, def.xMax - kEdge),
                                           std::clamp(position.y, def.yMin, def.yMax - kEdge)};

            // 통지는 틱 끝에 플레이어 이동과 같은 통으로 나간다(Zone::UpdateAoi).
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
    // 잠금 한 번
    const auto state = owner.Get<CombatComponent>()->GetStateView();
    const Senses senses{owner.GetPosition(), state.hp.IsDead(), context.deltaSeconds, state.hp.Ratio(),
                        state.isCasting};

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
    if (_knockedLeft > 0.0f && !senses.isDead)
    {
        _knockedLeft -= senses.deltaSeconds;
        return EMonsterActivity::Knocked;
    }
    _knockedLeft = 0.0f;

    Context context{*this, world, senses};
    TreeFor(_spec.ai)(context);
    return context.activity;
}

namespace
{
    // pack: 시야 Near(3x3, 칸 25)보다 안쪽이라 Near() 로 찾으면 된다.
    constexpr float kPackCallRadius = 20.0f;

    // ranged: 사거리의 이 비율보다 가까우면 물러난다.
    constexpr float kRangedKeepAwayRatio = 0.5f;

    // coward: 한 생에 한 번, 평소보다 빠르게.
    constexpr float kFleeHpRatio = 0.3f;
    constexpr float kFleeSeconds = 3.0f;
    constexpr float kFleeSpeedRatio = 1.3f;

    constexpr float kPatrolHalfSize = 12.0f;
    constexpr float kPatrolSpeedRatio = 0.5f;
    constexpr std::array<std::pair<float, float>, 4> kPatrolCorners{
        {{1.0f, 1.0f}, {-1.0f, 1.0f}, {-1.0f, -1.0f}, {1.0f, -1.0f}}};

    // boss: 광폭화는 기본 공격에만 곱한다(광역 기술 수치는 그대로).
    constexpr float kEnrageHpRatio = 0.5f;
    constexpr float kEnrageCooldownRatio = 0.6f;
    constexpr float kEnrageDamageRatio = 1.5f;

    // 물러나기·도망은 줄의 이 비율 안에서만(끝에서는 버틴다): 밖으로 가면 줄이 끊겨 싸움을 버리고 집으로 간다.
    constexpr float kRetreatLeashRatio = 0.8f;

    [[nodiscard]] Common::Position StepAway(const Common::Position from, const Common::Position away,
                                            const float maxStep) noexcept
    {
        const float dx = from.x - away.x;
        const float dy = from.y - away.y;
        const float distance = std::hypot(dx, dy);
        if (distance <= 0.0f)
        {
            // 겹쳐 있으면 아무 쪽으로나
            return Common::Position{from.x + maxStep, from.y};
        }
        return Common::Position{from.x + dx / distance * maxStep, from.y + dy / distance * maxStep};
    }
}

const Core::BtNode<MonsterAiComponent::Context>& MonsterAiComponent::TreeFor(const EMonsterAi ai)
{
    using EStatus = Core::EBtStatus;
    using Node = Core::BtNode<Context>;

    // 트리는 상태가 없어(상태는 컴포넌트에) 같은 방식의 모든 몬스터가 한 벌을 같이 쓴다.
    static const auto s_trees = []
    {
        // ── 죽음 ──
        const Node isDead = Core::BtCondition<Context>([](const Context& c) { return c.senses.isDead; });
        const Node stayDead = [](Context& c)
        {
            c.activity = EMonsterActivity::Dead;
            return EStatus::Running;
        };

        // ── 대상 ──
        const Node keepOrFindTarget = [](Context& c)
        {
            auto& ai = c.ai;
            if (ai._isReturning)
            {
                // 돌아가는 동안 맞은 것은 버린다: 집에 닿은 뒤 예전 원한으로 다시 뛰쳐나가지 않게.
                ai._aggro = {};
                ai._called = {};
                return EStatus::Failure;
            }

            const auto tryTake = [&c](const Common::UnitId candidate)
            {
                if (candidate.IsValid())
                {
                    if (const auto view = c.world.FindTarget(candidate); view && view->isAlive)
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
            // 도망을 다음 싸움으로 넘기지 않는다
            ai._fleeLeft = 0.0f;

            // 한 번만 묻는다: 병렬 틱이라 두 번 물으면 그 사이 떠나 빈 답이 올 수 있다.
            const auto tryNearest = [&c, &tryTake]
            {
                const auto nearest = c.world.FindNearestPlayer(c.senses.self, c.ai._spec.aggroRadius);
                return nearest && tryTake(*nearest);
            };
            // 맞은 사람 > 부름 > 주변. 부름으로 잡은 대상은 다시 부르지 않는다: 부름이 반경을 넘어 줄줄이 퍼지지 않게.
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
            c.ai._isReturning = true;
            return EStatus::Failure;
        };

        // ── 공격·추격 ──
        const Node inAttackRange = Core::BtCondition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.target.position) <= c.ai._spec.bite.range;
        });

        // 쿨다운 중이면 존이 거절해도 이번 틱엔 "공격 중"이다(제자리에서 기다린다).
        const auto attackWith = [](const Common::SkillId skill)
        {
            return Node{[skill](Context& c)
            {
                auto spec = c.ai._spec.bite;
                if (c.ai._isEnraged)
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
        const Node meleeFight = Core::BtSelector<Context>(
            Core::BtSequence<Context>(inAttackRange, attackWith(Common::kMonsterAttackSkill)), chase);

        const Node tooClose = Core::BtCondition<Context>([](const Context& c)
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
        const Node rangedFight = Core::BtSelector<Context>(
            Core::BtSequence<Context>(tooClose, backAway),
            Core::BtSequence<Context>(inAttackRange, attackWith(Common::kMonsterAttackSkill)), chase);

        const Node shouldFlee = [](Context& c)
        {
            auto& ai = c.ai;
            if (ai._fleeLeft <= 0.0f && !ai._hasFled && c.senses.hpRatio <= kFleeHpRatio)
            {
                ai._hasFled = true;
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
        const Node cowardFight = Core::BtSelector<Context>(Core::BtSequence<Context>(shouldFlee, flee), meleeFight);

        // boss: 시전 중에는 움직이면 취소되므로 서서 기다린다.
        const Node holdCast = [](Context& c)
        {
            if (!c.senses.isCasting)
            {
                return EStatus::Failure;
            }
            c.activity = EMonsterActivity::Slam;
            return EStatus::Running;
        };
        const Node checkEnrage = [](Context& c)
        {
            if (!c.ai._isEnraged && c.senses.hpRatio <= kEnrageHpRatio)
            {
                c.ai._isEnraged = true;
            }
            // 표시만 하고 다음 가지로
            return EStatus::Failure;
        };
        const Node slam = [](Context& c)
        {
            // 쿨다운을 먼저 본다: 쿨다운 중이면 둘레를 뒤지지 않고 바로 평소 공격으로.
            const auto& spec = c.ai._spec.areaSkill;
            if (!c.ai._isEnraged || !spec.id.IsValid() || !c.world.IsSkillReady(spec))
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
        const Node bossFight = Core::BtSelector<Context>(holdCast, checkEnrage, slam, meleeFight);

        // ── 귀환·순찰·대기 ──
        const Node awayFromHome = Core::BtCondition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.ai._home) > kHomeTolerance;
        });
        const Node isReturning = Core::BtCondition<Context>([](const Context& c) { return c.ai._isReturning; });
        const Node returnHome = [](Context& c)
        {
            const auto next = StepToward(c.senses.self, c.ai._home, c.MaxStep(), 0.0f);
            c.world.MoveTo(next);
            if (Distance(next, c.ai._home) <= kHomeTolerance)
            {
                c.ai._isReturning = false;
            }
            c.activity = EMonsterActivity::Return;
            return EStatus::Running;
        };
        const Node idle = [](Context& c)
        {
            c.ai._isReturning = false;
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

        const auto build = [&](const Node& fight, const Node& rest)
        {
            return Core::BtSelector<Context>(
                Core::BtSequence<Context>(isDead, stayDead),
                Core::BtSequence<Context>(keepOrFindTarget, withinLeash, fight),
                rest);
        };
        const Node homeThenIdle = Core::BtSelector<Context>(Core::BtSequence<Context>(awayFromHome, returnHome), idle);
        // 순찰은 늘 집에서 떨어져 있으므로 줄이 끊겨 돌아가는 중일 때만 집으로 간다.
        const Node homeThenPatrol = Core::BtSelector<Context>(Core::BtSequence<Context>(isReturning, returnHome),
                                                              patrol);

        // 테스트 몹: 죽음(생기지 않지만 뼈대 그대로) 아니면 늘 제자리 대기. 맞아도 원한을 들지 않는다.
        const Node stand = [](Context& c)
        {
            c.ai._aggro = {};
            c.ai._called = {};
            c.ai._target = {};
            c.activity = EMonsterActivity::Idle;
            return EStatus::Running;
        };

        // 값으로 칸을 고르므로 값이 0 부터 빈틈없어야 한다(방식을 더하면 칸 수는 생성 목록을 따라 는다).
        static_assert([]
        {
            for (size_t index = 0; index < Common::kEMonsterAiValues.size(); ++index)
            {
                if (std::to_underlying(Common::kEMonsterAiValues[index]) != index)
                {
                    return false;
                }
            }
            return true;
        }());
        std::array<Node, Common::kEMonsterAiValues.size()> trees{};
        trees[std::to_underlying(EMonsterAi::Dummy)] = Core::BtSelector<Context>(
            Core::BtSequence<Context>(isDead, stayDead), stand);
        trees[std::to_underlying(EMonsterAi::Melee)] = build(meleeFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Ranged)] = build(rangedFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Coward)] = build(cowardFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Pack)] = build(meleeFight, homeThenIdle);
        trees[std::to_underlying(EMonsterAi::Patrol)] = build(meleeFight, homeThenPatrol);
        trees[std::to_underlying(EMonsterAi::Boss)] = build(bossFight, homeThenIdle);
        // 방식을 더하고 위 줄을 빠뜨리면 빈 트리를 부르기 전에 여기서 멈춘다.
        assert(std::ranges::all_of(trees, [](const Node& tree) { return static_cast<bool>(tree); }));
        return trees;
    }();
    return s_trees.at(std::to_underlying(ai));
}
