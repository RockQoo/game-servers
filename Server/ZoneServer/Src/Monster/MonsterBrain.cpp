#include "pch.h"
#include "Monster/MonsterBrain.h"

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

struct MonsterBrain::Context
{
    MonsterBrain& brain;
    IMonsterWorld& world;
    const Senses& senses;
    EMonsterActivity activity{EMonsterActivity::Idle};
    IMonsterWorld::TargetView target{};

    [[nodiscard]] float MaxStep() const noexcept { return brain._spec.speed * senses.deltaSeconds; }
};

EMonsterActivity MonsterBrain::Tick(IMonsterWorld& world, const Senses& senses)
{
    Context context{*this, world, senses};
    Tree()(context);
    return context.activity;
}

const Bt::Node<MonsterBrain::Context>& MonsterBrain::Tree()
{
    // 트리는 상태가 없어 모든 몬스터가 한 벌을 같이 쓴다. 함수 안 static 이라 첫 호출 때 한 번만 만든다.
    static const Bt::Node<Context> s_tree = []
    {
        using Bt::EStatus;
        using Node = Bt::Node<Context>;

        // ── 죽음 ──
        const Node isDead = Bt::Condition<Context>([](const Context& c) { return c.senses.dead; });
        const Node canRevive = Bt::Condition<Context>([](const Context& c) { return c.senses.canRevive; });
        const Node respawn = [](Context& c)
        {
            c.world.Respawn(c.brain._home);
            c.brain._target = {};
            c.brain._returning = false;
            c.brain._aggro.store({}, std::memory_order_relaxed);
            c.activity = EMonsterActivity::Idle;
            return EStatus::Running;
        };
        const Node stayDead = [](Context& c)
        {
            c.activity = EMonsterActivity::Dead;
            return EStatus::Running;
        };

        // ── 대상 ──
        // 지금 대상이 살아 있으면 그대로, 없으면 때린 사람, 그것도 없으면 주변에서 가장 가까운 플레이어.
        const Node keepOrFindTarget = [](Context& c)
        {
            auto& brain = c.brain;
            if (brain._returning)
            {
                // 돌아가는 동안 맞은 것은 버린다 -- 집에 닿은 뒤에 예전 원한으로 다시 뛰쳐나가지 않게.
                brain._aggro.store({}, std::memory_order_relaxed);
                return EStatus::Failure;
            }

            const auto tryTake = [&c](const Common::UnitId candidate)
            {
                if (candidate.IsValid())
                {
                    if (const auto view = c.world.FindTarget(candidate); view && view->alive)
                    {
                        c.brain._target = candidate;
                        c.target = *view;
                        return true;
                    }
                }
                return false;
            };

            if (tryTake(brain._target))
            {
                return EStatus::Success;
            }
            brain._target = {};

            if (tryTake(brain._aggro.exchange({}, std::memory_order_acq_rel)))
            {
                return EStatus::Success;
            }

            const auto nearest = c.world.FindNearestPlayer(c.senses.self, brain._spec.aggroRadius);
            return nearest && tryTake(*nearest) ? EStatus::Success : EStatus::Failure;
        };

        const Node withinLeash = [](Context& c)
        {
            if (Distance(c.senses.self, c.brain._home) <= c.brain._spec.leashRadius)
            {
                return EStatus::Success;
            }
            c.brain._target = {};
            c.brain._returning = true;
            return EStatus::Failure;
        };

        const Node inAttackRange = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.target.position) <= c.brain._spec.bite.range;
        });
        const Node attack = [](Context& c)
        {
            // 쿨다운 중이면 존이 거절한다 -- 그래도 이번 틱엔 "공격 중"이다(제자리에서 기다린다).
            c.world.Attack(c.brain._target);
            c.activity = EMonsterActivity::Attack;
            return EStatus::Running;
        };
        const Node chase = [](Context& c)
        {
            c.world.MoveTo(StepToward(c.senses.self, c.target.position, c.MaxStep(),
                                      c.brain._spec.bite.range * kChaseStopRatio));
            c.activity = EMonsterActivity::Chase;
            return EStatus::Running;
        };

        // ── 귀환·대기 ──
        const Node awayFromHome = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.brain._home) > kHomeTolerance;
        });
        const Node returnHome = [](Context& c)
        {
            const auto next = StepToward(c.senses.self, c.brain._home, c.MaxStep(), 0.0f);
            c.world.MoveTo(next);
            if (Distance(next, c.brain._home) <= kHomeTolerance)
            {
                c.brain._returning = false;
            }
            c.activity = EMonsterActivity::Return;
            return EStatus::Running;
        };
        const Node idle = [](Context& c)
        {
            c.brain._returning = false;
            c.activity = EMonsterActivity::Idle;
            return EStatus::Running;
        };

        return Bt::Selector<Context>(
            Bt::Sequence<Context>(isDead, Bt::Selector<Context>(Bt::Sequence<Context>(canRevive, respawn), stayDead)),
            Bt::Sequence<Context>(keepOrFindTarget, withinLeash,
                                  Bt::Selector<Context>(Bt::Sequence<Context>(inAttackRange, attack), chase)),
            Bt::Sequence<Context>(awayFromHome, returnHome),
            idle);
    }();
    return s_tree;
}
