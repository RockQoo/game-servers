#include <gtest/gtest.h>

#include "Bot/BotBrain.h"
#include "BotTestSupport.h"

namespace
{
    using Common::EBotState;
    using Clock = BotBrain::Clock;

    class BotBrainTest : public ::testing::Test
    {
    protected:
        BotBrain::Context Think(const int32_t hp, std::vector<BotBrain::SeenUnit> units)
        {
            _units = std::move(units);
            BotBrain::Context context{
                .now = _now,
                .self = _self,
                .hp = hp,
                .maxHp = 100,
                .hpKnown = true,
                .units = _units,
                .waypoints = _waypoints,
                .attackRange = 5.0f,
                .attackCooldown = std::chrono::milliseconds{700},
                .config = &_config,
                .memory = &_memory,
            };
            BotBrain::Think(context);
            return context;
        }

        static BotBrain::SeenUnit Monster(const int64_t id, const float x, const float y)
        {
            return {Common::UnitId{id}, Common::EUnitKind::Monster, Common::Position{x, y}};
        }

        static BotBrain::SeenUnit Loot(const int64_t id, const float x, const float y)
        {
            return {Common::UnitId{id}, Common::EUnitKind::Loot, Common::Position{x, y}};
        }

        Clock::time_point _now{Clock::now()};
        Common::Position _self{100.0f, 100.0f};
        std::vector<Common::Position> _waypoints{{110.0f, 100.0f}, {110.0f, 110.0f}};
        std::vector<BotBrain::SeenUnit> _units;
        BotBrainConfig _config{};
        BotBrain::Memory _memory{};
    };

    TEST_F(BotBrainTest, BranchesFollowThePriorityDeadRestLootHuntMove)
    {
        const std::vector all{Monster(1, 103.0f, 100.0f), Loot(2, 101.0f, 100.0f)};
        EXPECT_EQ(Think(0, all).state, EBotState::Dead) << "죽음이 가장 먼저";
        EXPECT_EQ(Think(10, all).state, EBotState::Resting) << "HP 10% < 30%";
        _memory = {};
        _config.restBelowRatio = 0.0f;
        EXPECT_EQ(Think(100, all).state, EBotState::Looting) << "룻이 있으면 사냥보다 줍기";
        EXPECT_EQ(Think(100, {Monster(1, 103.0f, 100.0f)}).state, EBotState::Hunting);
        EXPECT_EQ(Think(100, {}).state, EBotState::Moving);

        // 가지 순서가 bot.yml EBotState 값 순서와 같다(클라이언트 BT 패널이 값 순서로 목록을 그린다).
        static_assert(EBotState::Dead < EBotState::Resting && EBotState::Resting < EBotState::Looting
                      && EBotState::Looting < EBotState::Hunting && EBotState::Hunting < EBotState::Moving);
    }

    TEST_F(BotBrainTest, DeadBotNeitherMovesNorAttacks)
    {
        const auto context = Think(0, {Monster(1, 103.0f, 100.0f)});
        EXPECT_FALSE(context.goal.has_value());
        EXPECT_FALSE(context.attack.has_value());
    }

    TEST_F(BotBrainTest, RestLastsItsDurationThenWaitsForTheCooldownBeforeRestingAgain)
    {
        _config.restDuration = std::chrono::milliseconds{1000};
        _config.restCooldown = std::chrono::milliseconds{5000};
        EXPECT_EQ(Think(10, {}).state, EBotState::Resting);
        _now += std::chrono::milliseconds{500};
        EXPECT_EQ(Think(10, {}).state, EBotState::Resting);
        EXPECT_FALSE(Think(10, {}).goal.has_value()) << "쉬는 동안은 서 있다";
        _now += std::chrono::milliseconds{600};
        EXPECT_EQ(Think(10, {}).state, EBotState::Moving) << "쉬기가 끝나면 HP 가 그대로여도 쿨다운 동안은 다시 쉬지 않는다";
        _now += std::chrono::milliseconds{5000};
        EXPECT_EQ(Think(10, {}).state, EBotState::Resting);
    }

    TEST_F(BotBrainTest, HuntApproachesThenAttacksOnlyInRangeAndAfterTheCooldown)
    {
        _config.restBelowRatio = 0.0f;
        auto away = Think(100, {Monster(7, 115.0f, 100.0f)});
        EXPECT_EQ(away.state, EBotState::Hunting);
        ASSERT_TRUE(away.goal.has_value());
        EXPECT_FLOAT_EQ(away.goal->x, 115.0f);
        EXPECT_FALSE(away.attack.has_value()) << "사거리(5) 밖";

        auto close = Think(100, {Monster(7, 103.0f, 100.0f)});
        ASSERT_TRUE(close.attack.has_value());
        EXPECT_EQ(*close.attack, Common::UnitId{7});
        EXPECT_FALSE(Think(100, {Monster(7, 103.0f, 100.0f)}).attack.has_value()) << "쿨다운 안";
        _now += std::chrono::milliseconds{700};
        EXPECT_TRUE(Think(100, {Monster(7, 103.0f, 100.0f)}).attack.has_value());
    }

    TEST_F(BotBrainTest, MonstersOutsideTheHuntRangeAreIgnored)
    {
        _config.restBelowRatio = 0.0f;
        _config.huntRange = 10.0f;
        EXPECT_EQ(Think(100, {Monster(1, 130.0f, 100.0f)}).state, EBotState::Moving);
    }

    TEST_F(BotBrainTest, LootIsPickedUpInReachAndNotHammered)
    {
        _config.restBelowRatio = 0.0f;
        EXPECT_FALSE(Think(100, {Loot(5, 110.0f, 100.0f)}).pickup.has_value()) << "멀면 다가가기만";
        auto reach = Think(100, {Loot(5, 101.0f, 100.0f)});
        ASSERT_TRUE(reach.pickup.has_value());
        EXPECT_EQ(*reach.pickup, Common::UnitId{5});
        EXPECT_FALSE(Think(100, {Loot(5, 101.0f, 100.0f)}).pickup.has_value());
        _now += BotBrain::kPickupResend;
        EXPECT_TRUE(Think(100, {Loot(5, 101.0f, 100.0f)}).pickup.has_value());
    }

    TEST_F(BotBrainTest, WalkCyclesThroughTheWaypoints)
    {
        _config.restBelowRatio = 0.0f;
        auto first = Think(100, {});
        ASSERT_TRUE(first.goal.has_value());
        EXPECT_FLOAT_EQ(first.goal->x, 110.0f);
        EXPECT_FLOAT_EQ(first.goal->y, 100.0f);

        _self = {110.0f, 100.0f};
        auto second = Think(100, {});
        EXPECT_FLOAT_EQ(second.goal->y, 110.0f) << "닿으면 다음 지점";
        _self = {110.0f, 110.0f};
        auto again = Think(100, {});
        EXPECT_FLOAT_EQ(again.goal->y, 100.0f) << "끝에서 처음으로 돈다";
    }

    TEST_F(BotBrainTest, NoWaypointsMeansStandStillWhileMoving)
    {
        _config.restBelowRatio = 0.0f;
        _waypoints.clear();
        const auto context = Think(100, {});
        EXPECT_EQ(context.state, EBotState::Moving);
        EXPECT_FALSE(context.goal.has_value());
    }
    // 경로가 사냥터를 지나면 사냥 범위 안에 늘 몬스터가 있어 이동 가지에 오지 못하고, 첫 경로 지점에 영영 닿지 않는다.
    TEST_F(BotBrainTest, HuntingNearTheStartDoesNotKeepTheBotFromItsPathForever)
    {
        _config.restBelowRatio = 0.0f;
        _waypoints = {{400.0f, 100.0f}, {400.0f, 200.0f}};
        bool moved = false;
        for (int i = 0; i < 1200 && !moved; ++i)
        {
            _now += std::chrono::milliseconds{100};
            moved = Think(100, {Monster(1, 103.0f, 100.0f)}).state == EBotState::Moving;
        }
        EXPECT_TRUE(moved) << "한 구간을 오래 못 가면 사냥을 멈추고 다음 지점으로 걷는다";

        _self = _waypoints[0];
        _now += std::chrono::milliseconds{100};
        EXPECT_EQ(Think(100, {Monster(2, 403.0f, 100.0f)}).state, EBotState::Hunting) << "지점에 닿으면 다시 사냥한다";
        EXPECT_EQ(_memory.waypointIndex, 1u);
    }
}
