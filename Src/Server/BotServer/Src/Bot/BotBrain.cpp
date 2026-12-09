#include "pch.h"
#include "Bot/BotBrain.h"

#include "Server/Common/Gen/Combat.h"
#include "Server/Core/Src/Ai/BehaviorTree.h"

namespace BotBrain
{
    namespace
    {
        using Common::EBotState;
        using Core::BtStatus;

        // 공격 사거리 경계에서 서고 쏘면 서버가 본 거리와 어긋나 거절된다(OutOfRange) -- 조금 안쪽에서 선다.
        constexpr float kRangeMargin = 0.5f;
        // 주울 수 있는 거리(Common::kPickupRange)보다 조금 안쪽.
        constexpr float kPickupReach = Common::kPickupRange - 0.5f;

        [[nodiscard]] const SeenUnit* Nearest(const Context& context, const Common::EUnitKind kind, const float within)
        {
            const SeenUnit* best = nullptr;
            auto bestDistance = within;
            for (const auto& unit : context.units)
            {
                if (unit.kind != kind
                    || (kind == Common::EUnitKind::Loot && context.memory->refusedLoots.contains(unit.unitId.Value())))
                {
                    continue;
                }
                if (const auto distance = Distance(context.self, unit.at); distance < bestDistance)
                {
                    best = &unit;
                    bestDistance = distance;
                }
            }
            return best;
        }

        [[nodiscard]] BtStatus Decide(Context& context, const EBotState state)
        {
            context.state = state;
            return BtStatus::Running;
        }

        [[nodiscard]] BtStatus Dead(Context& context)
        {
            // 서버가 자동으로 살린다(부활 통지로 HP 가 돌아온다). 그동안은 서서 기다린다.
            return Decide(context, EBotState::Dead);
        }

        [[nodiscard]] bool ShouldRest(Context& context)
        {
            auto& memory = *context.memory;
            if (context.now < memory.restUntil)
            {
                return true;
            }
            // 재현: BotManagerTest.LowHpBotCrossingIntoAZoneDoesNotRestBeforeItsNewHpArrives
            if (!context.hpKnown)
            {
                return false;
            }
            const auto low = context.maxHp > 0
                && static_cast<float>(context.hp) < static_cast<float>(context.maxHp) * context.config->restBelowRatio;
            if (!low || context.now < memory.restAgainAt)
            {
                return false;
            }
            memory.restUntil = context.now + context.config->restDuration;
            memory.restAgainAt = memory.restUntil + context.config->restCooldown;
            return true;
        }

        [[nodiscard]] BtStatus Loot(Context& context)
        {
            const auto* loot = Nearest(context, Common::EUnitKind::Loot, context.config->lootRange);
            if (loot == nullptr)
            {
                return BtStatus::Failure;
            }
            context.goal = loot->at;
            context.stopAt = kPickupReach - kRangeMargin;
            if (Distance(context.self, loot->at) <= kPickupReach)
            {
                auto& sentAt = context.memory->pickupSentAt[loot->unitId.Value()];
                if (context.now - sentAt >= kPickupResend)
                {
                    sentAt = context.now;
                    context.pickup = loot->unitId;
                }
            }
            return Decide(context, EBotState::Looting);
        }

        // 재현: BotBrainTest.HuntingNearTheStartDoesNotKeepTheBotFromItsPathForever
        [[nodiscard]] bool LegOverdue(const Context& context)
        {
            const auto timeout = context.config->legTimeout;
            return !context.waypoints.empty() && timeout > std::chrono::milliseconds::zero()
                && context.now - context.memory->legStartedAt >= timeout;
        }

        [[nodiscard]] BtStatus Hunt(Context& context)
        {
            if (LegOverdue(context))
            {
                return BtStatus::Failure;
            }
            const auto* monster = Nearest(context, Common::EUnitKind::Monster, context.config->huntRange);
            if (monster == nullptr)
            {
                return BtStatus::Failure;
            }
            const auto reach = std::max(context.attackRange - kRangeMargin, kRangeMargin);
            context.goal = monster->at;
            context.stopAt = reach * 0.8f;
            if (Distance(context.self, monster->at) <= reach && context.now >= context.memory->attackReadyAt)
            {
                context.memory->attackReadyAt = context.now + context.attackCooldown;
                context.attack = monster->unitId;
            }
            return Decide(context, EBotState::Hunting);
        }

        [[nodiscard]] BtStatus Walk(Context& context)
        {
            if (!context.waypoints.empty())
            {
                context.goal = context.waypoints[context.memory->waypointIndex];
                context.stopAt = 0.0f;
            }
            return Decide(context, EBotState::Moving);
        }

        // 트리는 하나를 모든 봇이 같이 쓴다(상태는 Context·Memory 에 있다). 가지 순서를 바꾸면 bot.yml 의 EBotState 순서도 바꾼다.
        [[nodiscard]] const Core::BtNode<Context>& Tree()
        {
            static const auto tree = Core::BtSelector<Context>(
                Core::BtSequence<Context>(Core::BtCondition<Context>([](const Context& context) { return context.hp <= 0; }),
                                          Core::BtNode<Context>(Dead)),
                Core::BtSequence<Context>(Core::BtCondition<Context>(ShouldRest),
                                          Core::BtNode<Context>([](Context& context) { return Decide(context, EBotState::Resting); })),
                Core::BtNode<Context>(Loot),
                Core::BtNode<Context>(Hunt),
                Core::BtNode<Context>(Walk));
            return tree;
        }
    }

    void Think(Context& context)
    {
        // 닿음은 가지와 상관없이 본다: 사냥하며 지나가도 그 지점은 지난 것이다.
        if (!context.waypoints.empty())
        {
            auto& memory = *context.memory;
            memory.waypointIndex %= context.waypoints.size();
            if (memory.legStartedAt == Clock::time_point{})
            {
                memory.legStartedAt = context.now;
            }
            if (Distance(context.self, context.waypoints[memory.waypointIndex]) <= kArriveDistance)
            {
                memory.waypointIndex = (memory.waypointIndex + 1) % context.waypoints.size();
                memory.legStartedAt = context.now;
            }
        }
        context.state = EBotState::None;
        context.goal.reset();
        context.stopAt = 0.0f;
        context.attack.reset();
        context.pickup.reset();
        (void)Tree()(context);
    }

    float Distance(const Common::Position& a, const Common::Position& b) noexcept
    {
        return std::hypot(a.x - b.x, a.y - b.y);
    }
}
