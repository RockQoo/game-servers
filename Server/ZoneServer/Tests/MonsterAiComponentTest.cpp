#include <gtest/gtest.h>

#include <set>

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
            if (nearestHitsLeft == 0 || !playerPresent || !playerAlive || std::hypot(player.x - from.x, player.y - from.y) > radius)
            {
                return std::nullopt;
            }
            nearestHitsLeft -= nearestHitsLeft > 0 ? 1 : 0;
            return kPlayer;
        }

        bool Attack(const UnitId target, const Common::SkillId skill, const Common::SkillSpec& spec) override
        {
            attacks.push_back(target);
            lastSkill = skill;
            lastSpec = spec;
            return true;
        }

        [[nodiscard]] bool IsSkillReady(const Common::SkillSpec&) const override { return !areaOnCooldown; }

        int32_t AttackArea(const Common::SkillSpec& spec) override
        {
            ++areaAsks;
            if (areaOnCooldown)
            {
                return 0;
            }
            const bool inside = playerPresent && playerAlive && std::hypot(player.x - self.x, player.y - self.y) <= spec.size;
            areaAttacks += inside ? 1 : 0;
            return inside ? 1 : 0;
        }

        void CallForHelp(const UnitId target, const float radius) override { calls.emplace_back(target, radius); }

        void MoveTo(const Position position) override { self = position; }

        Position self{50.0f, 50.0f};
        bool dead{false};
        Position player{0.0f, 0.0f};
        bool playerPresent{true};
        bool playerAlive{true};
        std::vector<UnitId> attacks;
        Common::SkillId lastSkill{};
        Common::SkillSpec lastSpec{};
        int32_t areaAttacks{};
        int32_t areaAsks{};             // AttackArea 를 부른 횟수(맞혔든 아니든)
        bool areaOnCooldown{false};     // 존이 "광역 기술 쿨다운 중"이라고 답하는 척(IsSkillReady false, AttackArea 0명)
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
            return _ai.Tick(_world, MonsterAiComponent::Senses{_world.self, _world.dead, kTick, _world.hpRatio});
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

    TEST_F(MonsterAiComponentTest, DeadMonsterLiesStillAndDoesNotAttackOrMove)
    {
        _world.player = {54.0f, 50.0f};
        Step();
        const auto attacksBefore = _world.attacks.size();
        _world.dead = true;
        _world.self = {60.0f, 60.0f};

        EXPECT_EQ(Step(), EMonsterActivity::Dead);
        EXPECT_EQ(Step(), EMonsterActivity::Dead) << "되살아나지 않는다(새 몬스터는 MonsterSpawner 가 세운다)";
        EXPECT_EQ(_world.attacks.size(), attacksBefore);
        EXPECT_FLOAT_EQ(_world.self.x, 60.0f) << "시체는 움직이지 않는다";
    }

    // ── 행동 방식(monsters.csv ai 열)마다 ──
    // 같은 가짜 세계에 방식만 바꾼 몬스터를 세운다.
    class MonsterAiKindTest : public ::testing::Test
    {
    protected:
        void Make(const EMonsterAi ai, const Common::SkillSpec bite = kMonsterSpec.bite)
        {
            auto spec = kMonsterSpec;
            spec.ai = ai;
            spec.bite = bite;
            _ai.emplace(Position{50.0f, 50.0f}, spec);
        }

        EMonsterActivity Step()
        {
            return _ai->Tick(_world, MonsterAiComponent::Senses{_world.self, _world.dead, kTick, _world.hpRatio});
        }

        [[nodiscard]] float DistanceToPlayer() const
        {
            return std::hypot(_world.player.x - _world.self.x, _world.player.y - _world.self.y);
        }

        FakeWorld _world;
        std::optional<MonsterAiComponent> _ai;
    };

    TEST_F(MonsterAiKindTest, RangedShootsFromAfarAndBacksAwayWhenTooClose)
    {
        Make(EMonsterAi::Ranged, Common::SkillSpec{10.0f, 1500, 6});
        _world.player = {58.0f, 50.0f};   // 8 떨어짐: 사거리(10) 안, 물러날 거리(5) 밖
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        EXPECT_EQ(_world.lastSkill, Common::kMonsterAttackSkill) << "몬스터 기본 공격 칸으로 판정한다(수치는 monsters.csv)";
        EXPECT_FLOAT_EQ(_world.self.x, 50.0f) << "사거리 안이면 다가가지 않는다";

        _world.player = {52.0f, 50.0f};   // 2 떨어짐 < 5
        const auto before = DistanceToPlayer();
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        EXPECT_GT(DistanceToPlayer(), before) << "붙으면 물러나면서 쏜다";
        EXPECT_EQ(_world.attacks.size(), 2u);
    }

    // 리뷰 C1-04: 붙어 따라오는 플레이어에게서 물러나도 줄(leash) 밖으로 나가 싸움을 버리지 않는다.
    TEST_F(MonsterAiKindTest, RangedBackingAwayStaysInsideTheLeash)
    {
        Make(EMonsterAi::Ranged, Common::SkillSpec{10.0f, 1500, 6});
        for (int32_t step = 0; step < 200; ++step)
        {
            _world.player = {_world.self.x - 2.0f, _world.self.y};   // 늘 집 쪽에서 2 거리로 붙는다
            const auto activity = Step();
            ASSERT_NE(activity, EMonsterActivity::Return) << step << "틱에 줄이 끊겼다";
            ASSERT_EQ(activity, EMonsterActivity::Attack) << step;
        }
        EXPECT_LE(std::hypot(_world.self.x - 50.0f, _world.self.y - 50.0f), kMonsterSpec.leashRadius + 1e-3f);
    }

    TEST_F(MonsterAiKindTest, CowardFleesOnceWhenHpIsLowThenFightsAgain)
    {
        Make(EMonsterAi::Coward);
        _world.player = {54.0f, 50.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Attack);

        _world.hpRatio = 0.25f;
        const auto before = DistanceToPlayer();
        EXPECT_EQ(Step(), EMonsterActivity::Flee);
        EXPECT_GT(DistanceToPlayer(), before) << "대상 반대쪽으로 뛴다";

        // 줄 끝(35 x 0.8)을 넘지 않는다.
        // 3초(30틱) 동안 도망친 뒤에는 다시 쫓는다. HP 는 그대로 낮지만 한 생에 한 번만 도망친다.
        int32_t fleeTicks = 1;
        while (Step() == EMonsterActivity::Flee && fleeTicks < 100)
        {
            ++fleeTicks;
        }
        EXPECT_NEAR(fleeTicks, 30, 1);
        EXPECT_LE(std::hypot(_world.self.x - 50.0f, _world.self.y - 50.0f), kMonsterSpec.leashRadius * 0.8f + 1e-3f);
        EXPECT_NE(_ai->GetLastActivity(), EMonsterActivity::Flee);
        EXPECT_NE(Step(), EMonsterActivity::Flee) << "두 번 도망치지 않는다";
    }

    // 리뷰 C1-05: 도망 중에 대상을 놓치면 도망도 끝난다 -- 남은 도망 시간이 나중의 다른 싸움으로 넘어가지 않는다.
    TEST_F(MonsterAiKindTest, CowardStopsFleeingWhenItLosesItsTarget)
    {
        Make(EMonsterAi::Coward);
        _world.player = {54.0f, 50.0f};
        _world.hpRatio = 0.25f;
        Step();
        EXPECT_EQ(Step(), EMonsterActivity::Flee);

        _world.playerPresent = false;   // 존을 떠났다
        for (int32_t step = 0; step < 100; ++step)
        {
            Step();   // 집으로 돌아가 쉰다
        }
        EXPECT_EQ(_ai->GetLastActivity(), EMonsterActivity::Idle);

        _world.playerPresent = true;
        _world.player = {_world.self.x + 4.0f, _world.self.y};
        EXPECT_EQ(Step(), EMonsterActivity::Attack) << "새 싸움은 도망부터 하지 않는다(한 생에 한 번은 이미 썼다)";
    }

    TEST_F(MonsterAiKindTest, PackCallsForHelpOnlyWhenItFirstTakesATarget)
    {
        Make(EMonsterAi::Pack);
        _world.player = {58.0f, 50.0f};
        Step();
        ASSERT_EQ(_world.calls.size(), 1u);
        EXPECT_EQ(_world.calls[0].first, kPlayer);
        EXPECT_GT(_world.calls[0].second, 0.0f);

        Step();
        Step();
        EXPECT_EQ(_world.calls.size(), 1u) << "같은 대상을 쫓는 동안은 다시 부르지 않는다";

        // 다른 방식은 부르지 않는다.
        Make(EMonsterAi::Melee);
        _world.calls.clear();
        Step();
        EXPECT_TRUE(_world.calls.empty());
    }

    TEST_F(MonsterAiKindTest, PatrolWalksAroundHomeAndStillChasesIntruders)
    {
        Make(EMonsterAi::Patrol);
        _world.player = {150.0f, 150.0f};   // 멀리
        EXPECT_EQ(Step(), EMonsterActivity::Patrol);
        EXPECT_NEAR(std::hypot(_world.self.x - 50.0f, _world.self.y - 50.0f), kMonsterSpec.speed * 0.5f * kTick, 1e-3f)
            << "순찰은 반 속도";

        // 한 바퀴를 돈다: 네 꼭짓점(집 +-12)을 모두 지난다.
        std::set<std::pair<int32_t, int32_t>> corners;
        for (int32_t step = 0; step < 400; ++step)
        {
            Step();
            if (std::abs(std::abs(_world.self.x - 50.0f) - 12.0f) < 0.6f && std::abs(std::abs(_world.self.y - 50.0f) - 12.0f) < 0.6f)
            {
                corners.emplace(_world.self.x > 50.0f, _world.self.y > 50.0f);
            }
        }
        EXPECT_EQ(corners.size(), 4u);

        _world.player = {_world.self.x + 8.0f, _world.self.y};   // 어그로(12) 안, 사거리(5) 밖
        EXPECT_EQ(Step(), EMonsterActivity::Chase) << "순찰 중에도 어그로 반경 안이면 쫓는다";
    }

    // 리뷰 C1-08(2026-12-05 TC: 20틱 중 20번 물었다): 광폭화 보스가 광역 쿨다운 중에도 틱마다 AttackArea 를 불러 Near 목록과
    // 대상 벡터를 새로 만들었다. 3단계에서 광역을 독립 기술(skills.csv boss_slam)로 바꾸며 IsSkillReady 로 쿨다운을 먼저 본다(사용자 결정 #10).
    TEST_F(MonsterAiKindTest, EnragedBossDoesNotAskForTheSlamWhileItCoolsDown)
    {
        Make(EMonsterAi::Boss);
        _world.player = {54.0f, 50.0f};
        _world.hpRatio = 0.4f;
        EXPECT_EQ(Step(), EMonsterActivity::Slam);
        _world.areaOnCooldown = true;
        _world.areaAsks = 0;
        for (int32_t tick = 0; tick < 20; ++tick)
        {
            Step();
        }
        EXPECT_EQ(_world.areaAsks, 0) << "쿨다운 중 광역을 물은 횟수";
    }

    TEST_F(MonsterAiKindTest, BossEnragesBelowHalfHpAndSlamsAround)
    {
        Make(EMonsterAi::Boss);
        _world.player = {54.0f, 50.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        EXPECT_EQ(_world.lastSpec.damage, kMonsterSpec.bite.damage);
        EXPECT_EQ(_world.areaAttacks, 0) << "광폭화 전엔 광역 공격이 없다";
        EXPECT_FALSE(_ai->IsEnraged());

        _world.hpRatio = 0.5f;
        EXPECT_EQ(Step(), EMonsterActivity::Slam) << "광폭화하면 둘레 광역 공격부터";
        EXPECT_TRUE(_ai->IsEnraged());
        EXPECT_EQ(_world.areaAttacks, 1);

        // 둘레(8) 밖이면 광역 대신 광폭화 수치의 평소 공격.
        _world.player = {57.0f, 50.0f};
        Make(EMonsterAi::Boss, Common::SkillSpec{10.0f, 1000, 10});
        _world.hpRatio = 0.4f;
        _world.self = {46.0f, 50.0f};   // 11: 어그로(12) 안, 사거리(10) 밖이라 다가간다
        EXPECT_EQ(Step(), EMonsterActivity::Chase);
        _world.self = {48.0f, 50.0f};   // 9: 광역(8) 밖, 사거리(10) 안
        EXPECT_EQ(Step(), EMonsterActivity::Attack);
        EXPECT_EQ(_world.lastSpec.damage, 15) << "피해 x1.5";
        EXPECT_EQ(_world.lastSpec.cooldownMs, 600) << "쿨다운 x0.6";

        _world.hpRatio = 1.0f;
        Step();
        EXPECT_TRUE(_ai->IsEnraged()) << "광폭화는 되돌리지 않는다";
    }

    // 광역(boss_slam)은 시전이 있다. 시전 중엔 움직이면 취소되므로 서서 기다린다 -- 쫓지도, 평소 공격도, 광역을 다시 묻지도 않는다.
    TEST_F(MonsterAiKindTest, CastingBossStandsStillUntilTheSlamLands)
    {
        Make(EMonsterAi::Boss);
        _world.hpRatio = 0.4f;
        _world.player = {58.0f, 50.0f};   // 8: 사거리(5) 밖이라 평소라면 다가간다
        const auto before = _world.self;
        const auto activity = _ai->Tick(_world, MonsterAiComponent::Senses{_world.self, false, kTick, _world.hpRatio, true});
        EXPECT_EQ(activity, EMonsterActivity::Slam);
        EXPECT_FLOAT_EQ(_world.self.x, before.x) << "시전 중엔 움직이지 않는다";
        EXPECT_TRUE(_world.attacks.empty());
        EXPECT_EQ(_world.areaAsks, 0);
    }

    // 리뷰 R1: 가장 가까운 플레이어를 한 번 찾고 그 답으로 잡는다 -- 두 번 물으면 그 사이 떠난 경우 빈 값을 꺼낸다.
    TEST_F(MonsterAiComponentTest, NearestPlayerIsAskedOnceSoALeavingPlayerIsNotDereferenced)
    {
        _world.player = {58.0f, 50.0f};
        _world.nearestHitsLeft = 1;   // 첫 질문만 "있다"
        EXPECT_EQ(Step(), EMonsterActivity::Chase);
        EXPECT_EQ(_ai.GetTarget(), kPlayer);
    }

    // 리뷰 C1-03: 부르는 몬스터는 Near(자기 포함)로 자기에게도 부름을 넣는다. 이미 대상이 있으면 부름을 버려서,
    // 대상을 놓친 뒤 묵은 부름으로 어그로 반경 밖의 사람을 다시 쫓지 않는다.
    TEST_F(MonsterAiComponentTest, ACallWhileAlreadyChasingIsDropped)
    {
        _world.player = {58.0f, 50.0f};
        EXPECT_EQ(Step(), EMonsterActivity::Chase);
        _ai.OnCalledForHelp(kPlayer);   // 자기 부름(틱 뒤 ApplyAssists 가 넣는 것과 같다)

        _world.playerPresent = false;   // 존을 떠났다 -> 대상을 놓친다
        Step();
        _world.playerPresent = true;    // 돌아왔지만 어그로 반경(12) 밖
        _world.player = {_world.self.x + 30.0f, _world.self.y};
        Step();
        EXPECT_FALSE(_ai.GetTarget().IsValid()) << "묵은 부름으로 다시 쫓지 않는다";
    }
}
