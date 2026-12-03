#include <gtest/gtest.h>

#include "Monster/MonsterAiComponent.h"

// 몬스터 행동 트리. AI 의 판단(Tick)은 IMonsterWorld 만 알아서 가짜 세계로 한 틱씩 밟아 본다.
// 플레이어 한 명(id 1)이 있고, 위치와 생존을 테스트가 정한다.
namespace
{
    using Common::Position;
    using Common::UnitId;

    constexpr UnitId kPlayer{1};
    constexpr float kTick = 0.1f;

    class FakeWorld final : public IMonsterWorld
    {
    public:
        [[nodiscard]] std::optional<TargetView> FindTarget(const UnitId target) const override
        {
            if (target != kPlayer || !playerPresent)
            {
                return std::nullopt;
            }
            return TargetView{player, playerAlive};
        }

        [[nodiscard]] std::optional<UnitId> FindNearestPlayer(const Position from, const float radius) const override
        {
            if (!playerPresent || !playerAlive || std::hypot(player.x - from.x, player.y - from.y) > radius)
            {
                return std::nullopt;
            }
            return kPlayer;
        }

        bool Attack(const UnitId target) override
        {
            attacks.push_back(target);
            return true;
        }

        void MoveTo(const Position position) override { self = position; }

        void Respawn(const Position home) override
        {
            self = home;
            dead = false;
            ++respawns;
        }

        Position self{50.0f, 50.0f};
        bool dead{false};
        bool canRevive{false};
        Position player{0.0f, 0.0f};
        bool playerPresent{true};
        bool playerAlive{true};
        std::vector<UnitId> attacks;
        int32_t respawns{0};
    };

    class MonsterAiComponentTest : public ::testing::Test
    {
    protected:
        EMonsterActivity Step()
        {
            return _ai.Tick(_world, MonsterAiComponent::Senses{_world.self, _world.dead, _world.canRevive, kTick});
        }

        [[nodiscard]] float DistanceToPlayer() const
        {
            return std::hypot(_world.player.x - _world.self.x, _world.player.y - _world.self.y);
        }

        FakeWorld _world;
        MonsterAiComponent _ai{Position{50.0f, 50.0f}, kMonsterSpec};
    };

    TEST_F(MonsterAiComponentTest, IdlesWhenNobodyIsNear)
    {
        _world.player = {90.0f, 90.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Idle);
        EXPECT_FLOAT_EQ(_world.self.x, 50.0f);
    }

    TEST_F(MonsterAiComponentTest, ChasesAPlayerInsideTheAggroRadiusThenBitesInRange)
    {
        _world.player = {60.0f, 50.0f};   // 10 떨어짐 < 어그로 12
        EXPECT_EQ(Step(), EMonsterActivity::Chase);
        EXPECT_EQ(_ai.GetTarget(), kPlayer);
        EXPECT_NEAR(_world.self.x, 50.0f + kMonsterSpec.speed * kTick, 1e-4f) << "한 틱에 속도 x 시간만큼";

        for (int32_t step = 0; step < 20 && DistanceToPlayer() > kMonsterSpec.bite.range; ++step)
        {
            Step();
        }
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        EXPECT_EQ(_world.attacks.back(), kPlayer);
        EXPECT_GE(DistanceToPlayer(), kMonsterSpec.bite.range * 0.5f) << "대상 위에 겹치지 않고 사거리 안쪽에서 멈춘다";
    }

    TEST_F(MonsterAiComponentTest, BeingHitFromOutsideTheAggroRadiusStillStartsAChase)
    {
        _world.player = {70.0f, 50.0f};   // 20 떨어짐: 원거리로 맞았다
        EXPECT_EQ(Step(), EMonsterActivity::Idle);
        _ai.OnAttacked(kPlayer);
        EXPECT_EQ(Step(), EMonsterActivity::Chase);
        EXPECT_EQ(_ai.GetTarget(), kPlayer);
    }

    TEST_F(MonsterAiComponentTest, LeashBreaksTheChaseAndIgnoresAggroUntilHome)
    {
        _world.player = {60.0f, 50.0f};
        Step();
        // 플레이어가 줄 밖으로 달아나고 몬스터가 따라가 줄 끝을 넘는다.
        _world.player = {95.0f, 50.0f};
        _world.self = {50.0f + kMonsterSpec.leashRadius + 1.0f, 50.0f};

        EXPECT_EQ(Step(), EMonsterActivity::Return) << "줄이 끊기면 집으로";
        EXPECT_EQ(_ai.GetTarget(), UnitId{});

        _ai.OnAttacked(kPlayer);
        EXPECT_EQ(Step(), EMonsterActivity::Return) << "돌아가는 동안엔 맞아도 돌아서지 않는다";

        auto activity = EMonsterActivity::Return;
        for (int32_t step = 0; step < 40 && activity == EMonsterActivity::Return; ++step)
        {
            activity = Step();
        }
        EXPECT_EQ(activity, EMonsterActivity::Idle) << "돌아가는 동안 맞은 것은 잊는다(플레이어는 어그로 반경 밖)";
        EXPECT_NEAR(_world.self.x, 50.0f, 0.5f);
        _world.player = {58.0f, 50.0f};   // 어그로 반경(12) 안, 사거리(5) 밖
        EXPECT_EQ(Step(), EMonsterActivity::Chase) << "집에 닿으면 다시 어그로를 받는다";
    }

    TEST_F(MonsterAiComponentTest, DropsATargetThatDiedOrLeft)
    {
        _world.player = {54.0f, 50.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        _world.playerAlive = false;
        EXPECT_EQ(Step(), EMonsterActivity::Idle) << "죽은 대상은 버린다";
        EXPECT_EQ(_ai.GetTarget(), UnitId{});

        _world.playerAlive = true;
        Step();
        _world.playerPresent = false;
        EXPECT_NE(Step(), EMonsterActivity::Attack) << "존을 떠난 대상도 버린다";
        EXPECT_EQ(_ai.GetTarget(), UnitId{});
    }

    TEST_F(MonsterAiComponentTest, DeadMonsterWaitsThenRespawnsAtHomeForgettingEverything)
    {
        _world.player = {54.0f, 50.0f};
        Step();
        _world.self = {60.0f, 60.0f};
        _world.dead = true;
        EXPECT_EQ(Step(), EMonsterActivity::Dead);
        EXPECT_EQ(_world.respawns, 0);

        _world.canRevive = true;
        Step();
        EXPECT_EQ(_world.respawns, 1);
        EXPECT_FLOAT_EQ(_world.self.x, 50.0f);
        EXPECT_EQ(_ai.GetTarget(), UnitId{}) << "부활하면 원한을 잊는다";
    }
}
