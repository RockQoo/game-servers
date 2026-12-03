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
        ZoneMonsterWorld(Zone& zone, Unit& self, const MonsterSpec& spec, const CombatComponent::Clock::time_point now) noexcept
            : _zone(zone)
            , _self(self)
            , _spec(spec)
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

        bool Attack(const Common::UnitId target) override
        {
            return _zone.Combat().Request(_self, target, Common::ESkill::Melee, _spec.bite, _now).has_value();
        }

        void MoveTo(const Common::Position position) override
        {
            // 존 밖으로 나가지 않는다 -- 몬스터는 존 이동이 없다. 줄(leash) 안이라 보통은 걸리지 않는다.
            const auto& def = _zone.GetDef();
            constexpr float kEdge = 0.01f;
            const Common::Position clamped{std::clamp(position.x, def.xMin, def.xMax - kEdge),
                                           std::clamp(position.y, def.yMin, def.yMax - kEdge)};

            _self.Get<MoveComponent>().WLock()->Teleport(clamped.x, clamped.y);
            _zone.NotifyNear(_self.GetUnitId(), Common::Z2CMoveNotify{_self.GetUnitId(), clamped});
        }

        void Respawn(const Common::Position home) override
        {
            int32_t hp = 0;
            {
                auto combat = _self.Get<CombatComponent>().WLock();
                combat->Revive();
                hp = combat->GetHp();
            }
            _self.Get<MoveComponent>().WLock()->Teleport(home.x, home.y);
            _zone.NotifyNear(_self.GetUnitId(), Common::Z2CRespawnNotify{_self.GetUnitId(), home, hp});
        }

    private:
        Zone& _zone;
        Unit& _self;
        const MonsterSpec& _spec;
        const CombatComponent::Clock::time_point _now;
    };
}

void MonsterAiComponent::OnTick(Unit& owner, const UnitTickContext& context)
{
    if (context.zone == nullptr)
    {
        return;
    }

    ZoneMonsterWorld world(*context.zone, owner, _spec, context.now);
    const auto& combat = owner.Get<CombatComponent>();
    const Senses senses{
        owner.GetPosition(),
        combat->IsDead(),
        combat->CanRevive(context.now, _spec.respawnDelay),
        context.deltaSeconds,
    };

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
    Tree()(context);
    return context.activity;
}

const Bt::Node<MonsterAiComponent::Context>& MonsterAiComponent::Tree()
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
            c.world.Respawn(c.ai._home);
            c.ai._target = {};
            c.ai._returning = false;
            c.ai._aggro = {};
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
            auto& ai = c.ai;
            if (ai._returning)
            {
                // 돌아가는 동안 맞은 것은 버린다 -- 집에 닿은 뒤에 예전 원한으로 다시 뛰쳐나가지 않게.
                ai._aggro = {};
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

            if (tryTake(std::exchange(ai._aggro, {})))
            {
                return EStatus::Success;
            }

            const auto nearest = c.world.FindNearestPlayer(c.senses.self, ai._spec.aggroRadius);
            return nearest && tryTake(*nearest) ? EStatus::Success : EStatus::Failure;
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

        const Node inAttackRange = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.target.position) <= c.ai._spec.bite.range;
        });
        const Node attack = [](Context& c)
        {
            // 쿨다운 중이면 존이 거절한다 -- 그래도 이번 틱엔 "공격 중"이다(제자리에서 기다린다).
            c.world.Attack(c.ai._target);
            c.activity = EMonsterActivity::Attack;
            return EStatus::Running;
        };
        const Node chase = [](Context& c)
        {
            c.world.MoveTo(StepToward(c.senses.self, c.target.position, c.MaxStep(),
                                      c.ai._spec.bite.range * kChaseStopRatio));
            c.activity = EMonsterActivity::Chase;
            return EStatus::Running;
        };

        // ── 귀환·대기 ──
        const Node awayFromHome = Bt::Condition<Context>([](const Context& c)
        {
            return Distance(c.senses.self, c.ai._home) > kHomeTolerance;
        });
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

        return Bt::Selector<Context>(
            Bt::Sequence<Context>(isDead, Bt::Selector<Context>(Bt::Sequence<Context>(canRevive, respawn), stayDead)),
            Bt::Sequence<Context>(keepOrFindTarget, withinLeash,
                                  Bt::Selector<Context>(Bt::Sequence<Context>(inAttackRange, attack), chase)),
            Bt::Sequence<Context>(awayFromHome, returnHome),
            idle);
    }();
    return s_tree;
}
