#include <gtest/gtest.h>

#include <set>

#include "Monster/MonsterAiComponent.h"

// AI 는 IMonsterWorld 만 알아 가짜 세계로 한 틱씩 밟는다. 플레이어는 한 명(id 1), 위치와 생존을 테스트가 정한다.
namespace
{
    using Common::Position;
    using Common::UnitId;

    constexpr UnitId kPlayer{1};
    constexpr float kTick = 0.1f;

    struct FakeWorld final : IMonsterWorld
    {
        [[nodiscard]] std::optional<TargetView> FindTarget(const UnitId target) const override
        {
            if (target != kPlayer || !isPlayerPresent)
            {
                return std::nullopt;
            }
            return TargetView{player, isPlayerAlive};
        }

        [[nodiscard]] std::optional<UnitId> FindNearestPlayer(const Position from, const float radius) const override
        {
            if (nearestHitsLeft == 0 || !isPlayerPresent || !isPlayerAlive
                || std::hypot(player.x - from.x, player.y - from.y) > radius)
            {
                return std::nullopt;
            }
            nearestHitsLeft -= nearestHitsLeft > 0 ? 1 : 0;
            return kPlayer;
        }

        bool TryAttack(const UnitId target, const Common::SkillId skill, const Common::SkillSpec& spec) override
        {
            attacks.push_back(target);
            lastSkill = skill;
            lastSpec = spec;
            return true;
        }

        [[nodiscard]] bool IsSkillReady(const Common::SkillSpec&) const override { return !isAreaOnCooldown; }

        int32_t AttackArea(const Common::SkillSpec& spec) override
        {
            ++areaAsks;
            if (isAreaOnCooldown)
            {
                return 0;
            }
            const bool isInside = isPlayerPresent && isPlayerAlive
                && std::hypot(player.x - self.x, player.y - self.y) <= spec.size;
            areaAttacks += isInside ? 1 : 0;
            return isInside ? 1 : 0;
        }

        void CallForHelp(const UnitId target, const float radius) override { calls.emplace_back(target, radius); }

        void MoveTo(const Position position) override { self = position; }

        Position self{50.0f, 50.0f};
        bool isDead{false};
        Position player{0.0f, 0.0f};
        bool isPlayerPresent{true};
        bool isPlayerAlive{true};
        std::vector<UnitId> attacks;
        Common::SkillId lastSkill{};
        Common::SkillSpec lastSpec{};
        int32_t areaAttacks{};
        // AttackArea 를 부른 횟수(맞혔든 아니든)
        int32_t areaAsks{};
        // 존이 "광역 기술 쿨다운 중"이라고 답하는 척(IsSkillReady false, AttackArea 0명)
        bool isAreaOnCooldown{false};
        std::vector<std::pair<UnitId, float>> calls;
        float hpRatio{1.0f};
        // 0 이 되면 FindNearestPlayer 가 없다고 답한다(음수 = 제한 없음). 병렬 틱에서 플레이어가 그 사이 떠난 경우.
        mutable int32_t nearestHitsLeft{-1};
    };

    class MonsterAiComponentTest : public ::testing::Test
    {
    protected:
        EMonsterActivity Step()
        {
            return _ai.Tick(_world, MonsterAiComponent::Senses{_world.self, _world.isDead, kTick, _world.hpRatio});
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
        // 10 떨어짐 < 어그로 12
        _world.player = {60.0f, 50.0f};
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
        // 20 떨어짐: 원거리로 맞았다
        _world.player = {70.0f, 50.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Idle);
        _ai.OnAttacked(kPlayer);
        EXPECT_EQ(Step(), EMonsterActivity::Chase);
        EXPECT_EQ(_ai.GetTarget(), kPlayer);
    }

    TEST_F(MonsterAiComponentTest, DropsATargetThatDiedOrLeft)
    {
        _world.player = {54.0f, 50.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        _world.isPlayerAlive = false;
        EXPECT_EQ(Step(), EMonsterActivity::Idle) << "죽은 대상은 버린다";
        EXPECT_EQ(_ai.GetTarget(), UnitId{});

        _world.isPlayerAlive = true;
        Step();
        _world.isPlayerPresent = false;
        EXPECT_NE(Step(), EMonsterActivity::Attack) << "존을 떠난 대상도 버린다";
        EXPECT_EQ(_ai.GetTarget(), UnitId{});
    }

    TEST_F(MonsterAiComponentTest, DeadMonsterLiesStillAndDoesNotAttackOrMove)
    {
        _world.player = {54.0f, 50.0f};
        Step();
        const auto attacksBefore = _world.attacks.size();
        _world.isDead = true;
        _world.self = {60.0f, 60.0f};

        EXPECT_EQ(Step(), EMonsterActivity::Dead);
        EXPECT_EQ(Step(), EMonsterActivity::Dead) << "되살아나지 않는다(새 몬스터는 MonsterSpawner 가 세운다)";
        EXPECT_EQ(_world.attacks.size(), attacksBefore);
        EXPECT_FLOAT_EQ(_world.self.x, 60.0f) << "시체는 움직이지 않는다";
    }

}
