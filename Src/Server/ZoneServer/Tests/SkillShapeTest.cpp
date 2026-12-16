#include <gtest/gtest.h>

#include "SkillZoneFixture.h"
#include "TestClasses.h"

// 직선 투사체·연쇄·시전자 이동·끌어당기기·마지막 타격 넉백(SkillTest 와 같은 틀).
namespace
{
    using namespace std::chrono_literals;
    using Common::EAttackReject;
    using Common::ESkillPhase;
    using Common::ESkillShape;
    using Common::SkillId;
    using Common::SkillSpec;
    using Common::UnitId;
    using TestSupport::SkillZoneTest;
    using TestSupport::WithHits;

    // 직선 투사체: 쏘는 순간 직선 위 대상을 정하고 거리/속도 뒤에 맞는다.
    [[nodiscard]] SkillSpec StraightProjectile(const uint8_t maxTargets)
    {
        auto spec = TestSupport::CsvSkill(SkillId{6});
        spec.castMs = 0;
        spec.projectileSpeed = 40.0f;
        spec.maxTargets = maxTargets;
        return spec;
    }

    TEST_F(SkillZoneTest, StraightProjectileStopsAtTheFirstUnit)
    {
        const auto spec = StraightProjectile(1);
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto first = AddMonster(100, 40.0f, 50.0f);
        const auto behind = AddMonster(101, 44.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        ASSERT_EQ(_notifies.size(), 1u);
        EXPECT_EQ(_notifies.front().phase, ESkillPhase::Launch);
        EXPECT_EQ(_notifies.front().target, first->GetUnitId());
        EXPECT_EQ(_notifies.front().durationMs, 250) << "처음 맞은 자리까지 10 / 40";
        EXPECT_FLOAT_EQ(_notifies.front().aimAt.x, 40.0f);

        _zone.Combat().Resolve(_start + 249ms);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp);
        _zone.Combat().Resolve(_start + 400ms);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - spec.damage);
        EXPECT_EQ(HpOf(*behind), kMonsterSpec.maxHp) << "관통이 아니면 첫 대상에서 멈춘다";
    }

    TEST_F(SkillZoneTest, PiercingProjectileHitsEachUnitWhenItArrives)
    {
        const auto spec = StraightProjectile(0);
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto first = AddMonster(100, 40.0f, 50.0f);
        const auto second = AddMonster(101, 44.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        EXPECT_EQ(_notifies.front().durationMs, 450) << "빗나가거나 관통이면 끝(18)까지";
        _zone.Combat().Resolve(_start + 250ms);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - spec.damage);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp) << "14 / 40 = 350ms 전";
        _zone.Combat().Resolve(_start + 350ms);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp - spec.damage);
    }

    TEST_F(SkillZoneTest, SpreadProjectilesFanOutFromTheFacing)
    {
        auto spec = StraightProjectile(1);
        spec.count = 3;
        spec.spreadDeg = 60.0f;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        // 시전자에서 10, 각 -30·0·+30도
        const auto right = AddMonster(100, 38.66f, 45.0f);
        const auto center = AddMonster(101, 40.0f, 50.0f);
        const auto left = AddMonster(102, 38.66f, 55.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        EXPECT_EQ(_notifies.size(), 3u) << "투사체마다 Launch";
        _zone.Combat().Resolve(_start + 1s);
        EXPECT_EQ(HpOf(*right), kMonsterSpec.maxHp - spec.damage);
        EXPECT_EQ(HpOf(*center), kMonsterSpec.maxHp - spec.damage);
        EXPECT_EQ(HpOf(*left), kMonsterSpec.maxHp - spec.damage);
    }

    // 연쇄: 앞쪽 부채꼴에서 가장 가까운 것부터, 앞 대상에서 가장 가까운 것으로 튄다. 같은 대상은 두 번 없다.
    TEST_F(SkillZoneTest, ChainJumpsToTheNearestUnhitUnitWithFallingDamage)
    {
        SkillSpec chain{.range = 20.0f, .damage = 30, .id = SkillId{27}, .shape = ESkillShape::Chain,
                        .origin = Common::ESkillOrigin::Self, .angleDeg = 60.0f, .maxTargets = 3};
        chain.count = 3;
        chain.chainRange = 8.0f;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto first = AddMonster(100, 38.0f, 50.0f);
        const auto second = AddMonster(101, 44.0f, 52.0f);
        const auto third = AddMonster(102, 50.0f, 50.0f);
        // 넷째(count 3 밖)
        const auto fourth = AddMonster(103, 56.0f, 50.0f);
        // 시전자 옆: 앞쪽 부채꼴 밖이고 첫 대상에서 튀는 거리 밖
        const auto aside = AddMonster(104, 32.0f, 40.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, chain, _start, {.x = 1.0f, .y = 0.0f}));
        _zone.Combat().Resolve(_start);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - 30);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp) << "한 번 튈 때마다 늦다";
        _zone.Combat().Resolve(_start + std::chrono::milliseconds{Common::kChainStepMs});
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp - 24);
        _zone.Combat().Resolve(_start + std::chrono::milliseconds{Common::kChainStepMs * 2});
        EXPECT_EQ(HpOf(*third), kMonsterSpec.maxHp - 19) << "30 x 0.8 x 0.8 반올림";
        _zone.Combat().Resolve(_start + 1s);
        EXPECT_EQ(HpOf(*fourth), kMonsterSpec.maxHp);
        EXPECT_EQ(HpOf(*aside), kMonsterSpec.maxHp);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - 30) << "같은 대상은 두 번 맞지 않는다";
    }

    [[nodiscard]] SkillSpec LungeSpec(const Common::ESkillMove move, const float distance, const int32_t fromMs,
                                  const int32_t toMs, const int32_t hitMs)
    {
        auto spec = WithHits(TestSupport::CsvSkill(SkillId{2}), {hitMs});
        spec.castMs = 0;
        spec.casterMove = move;
        spec.moveDistance = distance;
        spec.moveFromMs = fromMs;
        spec.moveToMs = toMs;
        return spec;
    }

    // 돌진은 요청 순간 서버 위치를 옮기고(넉백과 같은 보정 기다림) Move 통지를 먼저 보낸다.
    TEST_F(SkillZoneTest, LungeMovesTheCasterAtRequestTime)
    {
        const auto spec = LungeSpec(Common::ESkillMove::Lunge, 20.0f, 50, 350, 330);
        const auto knight = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        ASSERT_FALSE(_notifies.empty());
        EXPECT_EQ(_notifies.front().phase, ESkillPhase::Move);
        EXPECT_EQ(_notifies.front().durationMs, 350);
        EXPECT_FLOAT_EQ(_notifies.front().casterAt.x, 30.0f);
        EXPECT_FLOAT_EQ(_notifies.front().aimAt.x, 50.0f);
        EXPECT_FLOAT_EQ(knight->GetPosition().x, 50.0f);
    }

    TEST_F(SkillZoneTest, LungeStopsInFrontOfTheFirstUnitAndHitsFromThere)
    {
        const auto spec = LungeSpec(Common::ESkillMove::Lunge, 20.0f, 50, 350, 330);
        const auto knight = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 40.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        EXPECT_FLOAT_EQ(knight->GetPosition().x, 40.0f - Common::kLungeContactDistance);
        _zone.Combat().Resolve(_start + 329ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp);
        _zone.Combat().Resolve(_start + 330ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - spec.damage);
    }

    // 방패 돌진은 닿은 순간(이동 구간에서 간 거리만큼) 첫 타격이 당겨진다.
    TEST_F(SkillZoneTest, ChargeHitsWhenItTouches)
    {
        const auto spec = LungeSpec(Common::ESkillMove::Charge, 16.0f, 50, 600, 550);
        const auto knight = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 40.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        // 5 / 16 만큼 간 때: 50 + 0.3125 x 550 = 222
        _zone.Combat().Resolve(_start + 221ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp);
        _zone.Combat().Resolve(_start + 222ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - spec.damage);
    }

    TEST_F(SkillZoneTest, BlinkMovesTowardTheFacingInsideTheZone)
    {
        auto blink = TestSupport::CsvSkill(SkillId{7});
        blink.effect = Common::ESkillEffect::None;
        blink.durationMs = 0;
        blink.casterMove = Common::ESkillMove::Blink;
        blink.moveDistance = 32.0f;
        blink.moveFromMs = 120;
        blink.moveToMs = 120;
        const auto mage = AddPlayer(1, 30.0f, 80.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        Settle();

        EXPECT_EQ(_zone.Combat().RequestSkill(*mage, UnitId{}, blink, _start).error(), EAttackReject::BadAim);
        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, blink, _start, {.x = 0.0f, .y = 1.0f}));
        ASSERT_EQ(_notifies.size(), 1u) << "EffectStart 없이 Move 하나";
        EXPECT_EQ(_notifies.front().phase, ESkillPhase::Move);
        const auto at = mage->GetPosition();
        EXPECT_FLOAT_EQ(at.x, 30.0f);
        EXPECT_GT(at.y, 99.0f);
        EXPECT_LT(at.y, 100.0f) << "존 끝(반열린 구간) 안으로 자른다";
    }

    // 끌어당기기(음수 넉백)는 원 중심 쪽으로 당긴다. 시전자 쪽이 아니다.
    TEST_F(SkillZoneTest, PullDrawsTowardTheCircleCenter)
    {
        auto pull = TestSupport::CsvSkill(SkillId{5});
        pull.castMs = 0;
        pull.knockback = -6.0f;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        // 원 중심(44,50)에서 5: 중심 3 앞까지만 2 당긴다
        const auto target = AddMonster(100, 49.0f, 50.0f, kMonsterSpec);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, pull, _start, {.x = 1.0f, .y = 0.0f}));
        _zone.Combat().Resolve(_start);
        EXPECT_FLOAT_EQ(target->GetPosition().x, 47.0f);
    }

    TEST_F(SkillZoneTest, OnlyTheLastHitKnocksBack)
    {
        auto cleave = WithHits(TestSupport::CsvSkill(SkillId{2}), {0, 300});
        cleave.knockback = 5.0f;
        const auto knight = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 34.0f, 50.0f, kMonsterSpec);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), cleave, _start));
        _zone.Combat().Resolve(_start + 300ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - cleave.damage);
        EXPECT_FLOAT_EQ(target->GetPosition().x, 34.0f) << "앞 타격은 밀지 않는다";
        _zone.Combat().Resolve(_start + 600ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - cleave.damage * 2);
        EXPECT_FLOAT_EQ(target->GetPosition().x, 39.0f);
    }

    // 조준은 고정이라 동작 중 시전자가 칸을 옮겨도 남은 타격은 처음 모양 안 대상을 찾는다.
    TEST_F(SkillZoneTest, FixedAimStillFindsUnitsAfterTheCasterWalksAway)
    {
        auto cleave = WithHits(TestSupport::CsvSkill(SkillId{2}), {0, 300});
        cleave.castMs = 0;
        const auto knight = AddPlayer(1, 10.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 14.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), cleave, _start));
        _zone.Combat().Resolve(_start);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - cleave.damage);

        knight->Get<MoveComponent>().WLock()->Teleport(80.0f, 50.0f);
        Settle();
        const auto nearUnits = _zone.Aoi()->Near(knight->GetUnitId());
        ASSERT_TRUE(std::ranges::none_of(nearUnits, [&](const Unit::SPtr& unit) { return unit == target; }))
            << "시전자의 지금 Near 밖으로 나갔다";
        _zone.Combat().Resolve(_start + 300ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - cleave.damage * 2);
        EXPECT_FALSE(IsCasting(*knight));
    }

    // 연쇄의 뒤 타격도 남은 타격이다: 시전자가 존 이동을 시작하면 멈춘다.
    TEST_F(SkillZoneTest, ChainStopsWhenTheCasterStartsCrossingZones)
    {
        SkillSpec chain{.range = 20.0f, .damage = 30, .id = SkillId{27}, .shape = ESkillShape::Chain,
                        .origin = Common::ESkillOrigin::Self, .angleDeg = 60.0f, .maxTargets = 2};
        chain.count = 2;
        chain.chainRange = 8.0f;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto first = AddMonster(100, 38.0f, 50.0f);
        const auto second = AddMonster(101, 44.0f, 52.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, chain, _start, {.x = 1.0f, .y = 0.0f}));
        _zone.Combat().Resolve(_start);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - 30);
        ASSERT_TRUE(mage->TryBeginZoneCrossing());
        _zone.Combat().Resolve(_start + 1s);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp);
    }

    // 시전자가 떠나고 같은 id 의 새 객체가 들어와도 떠난 시전자의 남은 연쇄는 버린다.
    TEST_F(SkillZoneTest, ChainStopsWhenTheCasterIsReplacedBySameId)
    {
        SkillSpec chain{.range = 20.0f, .damage = 30, .id = SkillId{27}, .shape = ESkillShape::Chain,
                        .origin = Common::ESkillOrigin::Self, .angleDeg = 60.0f, .maxTargets = 2};
        chain.count = 2;
        chain.chainRange = 8.0f;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto first = AddMonster(100, 38.0f, 50.0f);
        const auto second = AddMonster(101, 44.0f, 52.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, chain, _start, {.x = 1.0f, .y = 0.0f}));
        _zone.Combat().Resolve(_start);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - 30);
        ASSERT_TRUE(_zone.Units().TryRemoveUnit(mage->GetUnitId()));
        const auto comeback = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        ASSERT_EQ(_zone.Units().FindUnit(mage->GetUnitId()), comeback);
        _zone.Combat().Resolve(_start + 1s);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp);
    }

    // 방패 돌진이 이미 닿아 첫 타격이 0 으로 당겨져도 시전 중 표시는 풀린다.
    TEST_F(SkillZoneTest, ChargeAlreadyTouchingStillEndsTheCast)
    {
        const auto spec = LungeSpec(Common::ESkillMove::Charge, 16.0f, 0, 600, 550);
        const auto knight = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 30.0f + Common::kLungeContactDistance, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, UnitId{}, spec, _start, {.x = 1.0f, .y = 0.0f}));
        _zone.Combat().Resolve(_start + 50ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - spec.damage);
        EXPECT_FALSE(IsCasting(*knight));
        const auto& thrust = TestSupport::CsvSkill(SkillId{3});
        EXPECT_TRUE(_zone.Combat().RequestSkill(*knight, UnitId{}, thrust, _start + 100ms, {.x = 1.0f, .y = 0.0f}))
            << "다른 범위 기술이 Casting 으로 거절되지 않는다";
    }

    // 연쇄 넉백의 기준은 시전자다(앞 대상 자리가 아니다). 대상마다 한 번씩 민다.
    TEST_F(SkillZoneTest, ChainKnocksEachUnitAwayFromTheCaster)
    {
        SkillSpec chain{.range = 20.0f, .damage = 1, .id = SkillId{27}, .shape = ESkillShape::Chain,
                        .origin = Common::ESkillOrigin::Self, .angleDeg = 60.0f, .maxTargets = 2};
        chain.count = 2;
        chain.chainRange = 8.0f;
        chain.knockback = 6.0f;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto first = AddMonster(100, 38.0f, 50.0f, kMonsterSpec);
        const auto second = AddMonster(101, 40.0f, 56.0f, kMonsterSpec);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, chain, _start, {.x = 1.0f, .y = 0.0f}));
        _zone.Combat().Resolve(_start + 1s);
        EXPECT_FLOAT_EQ(first->GetPosition().x, 44.0f);
        // 시전자(30,50) -> (40,56) 방향(10,6)/11.66 으로 6
        EXPECT_NEAR(second->GetPosition().x, 45.145f, 0.01f);
        EXPECT_NEAR(second->GetPosition().y, 59.087f, 0.01f);
    }
}
