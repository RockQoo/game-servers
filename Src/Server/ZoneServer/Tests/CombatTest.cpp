#include <gtest/gtest.h>

#include <set>

#include "Data/GameData.h"
#include "TestClasses.h"
#include "TestPlayer.h"
#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Player/PlayerContext.h"
#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Thread/WorkerPool.h"

// 전제: BROADCAST 레인이 없어 통지는 나가지 않는다(받는 사람을 보려면 SetFanoutObserverForTest).
namespace
{
    using TestSupport::kTestClassSpec;

    using namespace std::chrono_literals;
    using Clock = CombatComponent::Clock;
    using Common::EAttackReject;
    using Common::UnitId;

    TEST(CombatComponentTest, DamageStopsAtZeroAndOnlyTheKillingHitSaysKilled)
    {
        CombatComponent combat(30, std::nullopt);
        const auto now = Clock::now();

        const auto first = combat.TakeDamage(20, now);
        ASSERT_TRUE(first);
        EXPECT_EQ(first->hpAfter, 10);
        EXPECT_FALSE(first->killed);

        const auto second = combat.TakeDamage(20, now);
        ASSERT_TRUE(second);
        EXPECT_EQ(second->damage, 10) << "남은 만큼만 깎인다";
        EXPECT_TRUE(second->killed);

        EXPECT_FALSE(combat.TakeDamage(20, now).has_value()) << "죽은 대상은 더 맞지 않는다";
    }

    TEST(CombatComponentTest, ConcurrentHitsThroughTheLockKillExactlyOnce)
    {
        constexpr int32_t kMaxHp = 10'000;
        Core::RwLocked<CombatComponent> combat(kMaxHp, std::nullopt);
        std::atomic<int32_t> totalDamage{0};
        std::atomic<int32_t> kills{0};

        std::vector<std::jthread> threads;
        for (int32_t index = 0; index < 8; ++index)
        {
            threads.emplace_back([&]
            {
                while (const auto hit = combat.WLock()->TakeDamage(7, Clock::now()))
                {
                    totalDamage += hit->damage;
                    kills += hit->killed ? 1 : 0;
                }
            });
        }
        threads.clear();

        EXPECT_EQ(totalDamage.load(), kMaxHp);
        EXPECT_EQ(kills.load(), 1);
        EXPECT_TRUE(combat->IsDead());
    }

    TEST(CombatComponentTest, SkillSpendsMpAndNotEnoughMpRefusesWithoutBurningTheCooldown)
    {
        CombatComponent combat(100, 3000ms, false, uint8_t{1}, 10);
        const auto now = Clock::now();
        Common::SkillSpec spec = ClassSpec::kDefaultBasicAttack;
        spec.mpCost = 6;

        ASSERT_TRUE(combat.TryBeginSkill(spec.id, spec, now));
        EXPECT_EQ(combat.GetMpView().mp, 4);
        EXPECT_EQ(combat.TryBeginSkill(spec.id, spec, now + 1ms).error(), Common::EAttackReject::Cooldown) << "쿨다운이 MP 보다 먼저";
        EXPECT_EQ(combat.TryBeginSkill(spec.id, spec, now + 600ms).error(), Common::EAttackReject::NotEnoughMp);
        EXPECT_TRUE(combat.IsSkillReady(spec.id, now + 600ms)) << "MP 거절은 쿨다운을 쓰지 않는다";
        EXPECT_EQ(combat.GetMpView().mp, 4);

        spec.mpCost = 4;
        EXPECT_TRUE(combat.TryBeginSkill(spec.id, spec, now + 600ms)) << "딱 맞으면 쓴다";
        EXPECT_EQ(combat.GetMpView().mp, 0);

        CombatComponent noMp(100, 3000ms);   // 몬스터·max_mp 0 직업
        spec.mpCost = 50;
        EXPECT_TRUE(noMp.TryBeginSkill(spec.id, spec, now)) << "MP 를 쓰지 않는 유닛은 비용을 보지 않는다";
    }

    TEST(CombatComponentTest, RegenFillsOncePerBeatAndNotWhileDeadAndHealStopsAtTheMax)
    {
        CombatComponent combat(100, 3000ms, false, uint8_t{1}, 10, CombatComponent::Regen{.hp = 5, .mp = 2});
        const auto start = Clock::now();
        (void)combat.TakeDamage(30, start);
        ASSERT_TRUE(combat.TryBeginSkill(Common::SkillId{9}, Common::SkillSpec{.cooldownMs = 1, .id = Common::SkillId{9}, .mpCost = 9}, start));

        const auto first = combat.TryRegen(start, 3000ms);
        ASSERT_TRUE(first);
        EXPECT_EQ(first->now.hp.hp, 75);
        EXPECT_EQ(first->now.mp.mp, 3);
        EXPECT_FALSE(combat.TryRegen(start + 2999ms, 3000ms)) << "다음 박자 전";
        ASSERT_TRUE(combat.TryRegen(start + 3000ms, 3000ms));
        EXPECT_EQ(combat.GetHp(), 80);

        const auto healed = combat.TryHeal(50, 50);
        ASSERT_TRUE(healed);
        EXPECT_EQ(healed->hp.hp, 100) << "최대를 넘지 않는다";
        EXPECT_EQ(healed->mp.mp, 10);
        const auto full = combat.TryRegen(start + 6000ms, 3000ms);
        ASSERT_TRUE(full) << "가득 차 있어도 박자는 지나간다";
        EXPECT_FALSE(full->hpChanged);
        EXPECT_FALSE(full->mpChanged);

        (void)combat.TakeDamage(1000, start + 6000ms);
        EXPECT_FALSE(combat.TryRegen(start + 9000ms, 3000ms)) << "쓰러져 있으면 차지 않는다";
        EXPECT_FALSE(combat.TryHeal(10, 0)) << "쓰러져 있으면 물약도 안 된다";
        EXPECT_EQ(combat.GetHp(), 0);

        CombatComponent monster(100, std::nullopt);
        EXPECT_FALSE(monster.IsRegenDue(start)) << "회복이 없는 유닛(몬스터)은 박자도 없다";
    }

    TEST(CombatComponentTest, ReviveWaitsForTheDelayAndCooldownBlocksUntilReady)
    {
        CombatComponent combat(10, 3000ms);
        const auto diedAt = Clock::now();
        (void)combat.TakeDamage(10, diedAt);

        EXPECT_FALSE(combat.CanRevive(diedAt + 2999ms, 3000ms));
        EXPECT_TRUE(combat.CanRevive(diedAt + 3000ms, 3000ms));
        EXPECT_FALSE(combat.TryAutoRevive(diedAt + 2999ms)) << "부활 지연 전에는 일어나지 않는다";
        const auto revived = combat.TryAutoRevive(diedAt + 3000ms);
        ASSERT_TRUE(revived);
        EXPECT_EQ(revived->hp.hp, 10);
        EXPECT_EQ(combat.GetHp(), 10);
        EXPECT_FALSE(combat.CanRevive(diedAt + 9000ms, 3000ms)) << "살아 있으면 부활할 것이 없다";

        const auto now = Clock::now();
        EXPECT_TRUE(combat.TryUseSkill(TestSupport::kMeleeSkill, now, 600ms));
        EXPECT_FALSE(combat.TryUseSkill(TestSupport::kMeleeSkill, now + 599ms, 600ms));
        EXPECT_TRUE(combat.TryUseSkill(TestSupport::kRangedSkill, now + 1ms, 1000ms)) << "쿨다운은 기술마다 따로다";
        EXPECT_TRUE(combat.TryUseSkill(TestSupport::kMeleeSkill, now + 600ms, 600ms));
    }

    class AttackTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y,
                                                        const ClassSpec& classSpec = kTestClassSpec)
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, Common::ZoneId{1}, x, y, classSpec);
            _zone.Units().AddUnit(player);
            return player;
        }

        [[nodiscard]] std::shared_ptr<Monster> AddMonster(const int64_t id, const float x, const float y)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Common::Position{x, y});
            _zone.Units().AddUnit(monster);
            return monster;
        }

        [[nodiscard]] std::expected<PendingHit, EAttackReject>
        Request(Unit& attacker, const UnitId target, const Common::SkillId skill, const Clock::time_point now)
        {
            return _zone.Combat().Request(attacker, target, skill, TestSupport::TestSkillSpec(skill), now);
        }

        // 같은 시각에 Resolve 까지: 지연 없는 기술만 바로 들어간다.
        [[nodiscard]] std::expected<PendingHit, EAttackReject>
        Attack(Unit& attacker, const UnitId target, const Common::SkillId skill, const Clock::time_point now)
        {
            auto result = Request(attacker, target, skill, now);
            _zone.Combat().Resolve(now);
            return result;
        }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
    };

    TEST_F(AttackTest, RequestOnlyReservesAndTheHitLandsOnResolve)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto now = Clock::now();

        const auto hit = Request(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now);
        ASSERT_TRUE(hit);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp) << "판정만으로는 HP 가 깎이지 않는다";
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 1u);

        _zone.Combat().Resolve(now);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - hit->damage);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u);
        EXPECT_EQ(monster->Get<MonsterAiComponent>()->GetTarget(), UnitId{}) << "어그로는 다음 틱에 AI 가 받아 간다";
    }

    // 2 떨어진 대상, 초당 4 -> 500ms 뒤.
    TEST_F(AttackTest, ProjectileHitWaitsForItsTravelTime)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto now = Clock::now();
        const Common::SkillSpec slow{.range = 5.0f, .cooldownMs = 0, .damage = 7, .projectileSpeed = 4.0f};

        ASSERT_TRUE(_zone.Combat().Request(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, slow, now));
        _zone.Combat().Resolve(now + 499ms);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp);
        _zone.Combat().Resolve(now + 500ms);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - 7);
    }

    TEST_F(AttackTest, ResolveRechecksTheTarget)
    {
        const auto first = AddPlayer(1, 10.0f, 10.0f);
        const auto second = AddPlayer(2, 10.0f, 12.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto leaving = AddMonster(101, 10.0f, 8.0f);
        const auto now = Clock::now();
        const Common::SkillSpec lethal{.range = 5.0f, .cooldownMs = 0, .damage = 1000};

        ASSERT_TRUE(_zone.Combat().Request(*first, monster->GetUnitId(), TestSupport::kMeleeSkill, lethal, now));
        ASSERT_TRUE(_zone.Combat().Request(*second, monster->GetUnitId(), TestSupport::kMeleeSkill, lethal, now)) << "판정 때는 둘 다 살아 있다";
        ASSERT_TRUE(_zone.Combat().Request(*first, leaving->GetUnitId(), TestSupport::kRangedSkill, lethal, now));
        ASSERT_TRUE(_zone.Units().RemoveUnit(leaving->GetUnitId()));

        _zone.Combat().Resolve(now);
        EXPECT_TRUE(monster->IsDead());
        EXPECT_EQ(HpOf(*monster), 0) << "두 번째 적중은 죽은 대상이라 버려진다";
        EXPECT_FALSE(leaving->IsDead()) << "떠난 대상은 맞지 않는다";
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u);
    }

    TEST_F(AttackTest, RangeDecidesWhichSkillReaches)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 22.0f, 10.0f);   // 12 떨어져 있다
        const auto now = Clock::now();

        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now).error(), EAttackReject::OutOfRange);

        const auto hit = Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now);
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->damage, TestSupport::kTestRangedAttack.damage);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - hit->damage);
    }

    TEST_F(AttackTest, OutOfRangeDoesNotBurnTheCooldown)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 40.0f, 10.0f);
        const auto now = Clock::now();

        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now).error(), EAttackReject::OutOfRange);
        monster->Get<MoveComponent>().WLock()->Teleport(25.0f, 10.0f);
        EXPECT_TRUE(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now)) << "헛손질은 쿨다운을 태우지 않는다";
        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now + 999ms).error(), EAttackReject::Cooldown);
        EXPECT_TRUE(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now + 1000ms));
    }

    TEST_F(AttackTest, SelfUnknownAndDeadTargetsAreRejected)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        auto now = Clock::now();

        EXPECT_EQ(Attack(*player, player->GetUnitId(), TestSupport::kMeleeSkill, now).error(), EAttackReject::NoTarget);
        EXPECT_EQ(Attack(*player, UnitId{999}, TestSupport::kMeleeSkill, now).error(), EAttackReject::NoTarget);

        // 근거리 20 x 3 = 60 = 몬스터 HP.
        for (int32_t hit = 0; hit < 3; ++hit, now += 600ms)
        {
            ASSERT_TRUE(Attack(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now));
        }
        EXPECT_TRUE(monster->IsDead());
        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now).error(), EAttackReject::TargetDead);
        EXPECT_EQ(Attack(*monster, player->GetUnitId(), TestSupport::kMeleeSkill, now).error(), EAttackReject::AttackerDead);
    }

    TEST_F(AttackTest, PacketWithUnknownSkillIsRejectedBeforeAnyRule)
    {
        PlayerPacketDispatcher dispatcher;
        CombatComponent::RegisterHandlers(dispatcher);
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);

        const auto send = [&](const uint8_t skill)
        {
            Core::ByteWriter writer;
            writer << monster->GetUnitId() << skill;
            const auto payload = writer.Data();
            dispatcher.Dispatch(PacketId::C2ZAttack, PlayerContext{*player, _zone, PacketId::C2ZAttack, payload}, payload);
        };

        send(7);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u) << "없는 기술";
        send(TestSupport::kMeleeSkill.Value());
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 1u);
        _zone.Combat().Resolve(Clock::now());
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - kTestClassSpec.BasicAttack().damage);
    }

    // 거절은 Z2CAttackRejected 대신 판정 대기 수(GetPendingCount)로 본다.
    TEST_F(AttackTest, EachClassAttacksOnlyWithItsOwnSkillsAndItsNumbers)
    {
        PlayerPacketDispatcher dispatcher;
        CombatComponent::RegisterHandlers(dispatcher);
        const ClassSpec knightSpec{.classId = Common::ECharacterClass::Knight, .maxHp = 150, .moveSpeed = 30.0f,
                                   .skills = {Common::SkillSpec{.range = 5.0f, .cooldownMs = 600, .damage = 20, .id = TestSupport::kMeleeSkill, .maxTargets = 1}},
                                   .skillCount = 1};
        const ClassSpec mageSpec{.classId = Common::ECharacterClass::Mage, .maxHp = 90, .moveSpeed = 27.0f,
                                 .skills = {Common::SkillSpec{.range = 20.0f, .cooldownMs = 1000, .damage = 15, .id = TestSupport::kRangedSkill, .maxTargets = 1}},
                                 .skillCount = 1};
        const auto knight = AddPlayer(1, 10.0f, 10.0f, knightSpec);
        const auto mage = AddPlayer(2, 10.0f, 30.0f, mageSpec);
        const auto monster = AddMonster(100, 10.0f, 14.0f);   // 기사에게 4(근거리 안), 마법사에게 16(원거리 안·근거리 밖)

        EXPECT_EQ(knight->Get<CombatComponent>()->GetHpView().maxHp, 150) << "최대 HP 는 직업 수치";
        EXPECT_EQ(mage->Get<CombatComponent>()->GetHpView().maxHp, 90);
        EXPECT_EQ(knight->GetVariant(), std::to_underlying(Common::ECharacterClass::Knight)) << "출현 통지 variant = 직업";
        EXPECT_EQ(mage->GetVariant(), std::to_underlying(Common::ECharacterClass::Mage));

        const auto send = [&](Player& attacker, const Common::SkillId skill)
        {
            Core::ByteWriter writer;
            writer << monster->GetUnitId() << skill.Value();
            const auto payload = writer.Data();
            dispatcher.Dispatch(PacketId::C2ZAttack, PlayerContext{attacker, _zone, PacketId::C2ZAttack, payload}, payload);
        };

        send(*knight, TestSupport::kRangedSkill);
        send(*mage, TestSupport::kMeleeSkill);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u) << "그 직업 기술이 아닌 것은 판정 전에 거절";

        send(*knight, TestSupport::kMeleeSkill);
        send(*mage, TestSupport::kRangedSkill);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 2u) << "기사는 근거리 4, 마법사는 원거리 16 에서 맞힌다";
        _zone.Combat().Resolve(Clock::now());
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - 20 - 15) << "피해도 직업 수치";

        send(*mage, TestSupport::kRangedSkill);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u) << "쿨다운(1000ms)도 직업 수치";
    }

    TEST_F(AttackTest, MonsterFindsANearbyPlayerThroughTheGridAndBitesOnItsTick)
    {
        const auto player = AddPlayer(1, 53.0f, 50.0f);
        const auto monster = AddMonster(100, 50.0f, 50.0f);   // 3 떨어짐: 어그로·사거리 안
        const auto ai = [&] { return monster->Get<MonsterAiComponent>().RLock(); };

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});   // 편입 + 격자에 올림(몬스터는 아직 틱을 안 받았다)
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp);

        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});
        EXPECT_EQ(ai()->GetLastActivity(), EMonsterActivity::Attack);
        EXPECT_EQ(ai()->GetTarget(), player->GetUnitId());
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - kMonsterSpec.bite.damage) << "몬스터의 판정은 같은 틱 끝에 적용된다";

        _zone.Tick(UnitTickContext{0, 0.1f, start + 200ms, &_zone});
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - kMonsterSpec.bite.damage) << "쿨다운 중";
        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms + std::chrono::milliseconds{kMonsterSpec.bite.cooldownMs}, &_zone});
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - 2 * kMonsterSpec.bite.damage);
    }

    // 운영처럼 워커 풀로 병렬 틱을 돌아도 몬스터마다 Near 안 여럿 중 가장 가까운 플레이어를 고르고, 더 가까워도 쓰러졌거나
    // 존 이동 중인 플레이어는 건너뛴다(대상 찾기가 격자 잠금 안에서 raw 포인터만 모으고 거르기는 잠금 밖에서 한다).
    TEST_F(AttackTest, MonstersPickTheNearestPlayerWhenTickedOnAWorkerPool)
    {
        Core::WorkerPool pool(4);
        pool.Start("TestUnitTick");
        _zone.SetUnitTickPool(&pool);

        // 아래 두 무리는 칸 거리 3 이라 서로의 Near 가 아니다. 한 무리 안의 플레이어는 모두 몬스터의 Near·어그로 반경(12) 안이다.
        const auto west = AddPlayer(1, 40.0f, 20.0f);
        const auto east = AddPlayer(2, 50.0f, 20.0f);
        const auto alive = AddPlayer(3, 40.0f, 80.0f);
        const auto dead = AddPlayer(4, 48.0f, 80.0f);
        const auto crossing = AddPlayer(5, 47.0f, 80.0f);
        (void)dead->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, Clock::now());
        ASSERT_TRUE(crossing->TryBeginZoneCrossing());

        struct Expect
        {
            std::shared_ptr<Monster> monster;
            UnitId target;
        };
        std::vector<Expect> expects;
        int64_t nextId = 100;
        for (int dy = -2; dy <= 2; ++dy)
        {
            const auto y = static_cast<float>(dy);
            // x 41~44 는 west, 46~49 는 east 가 더 가깝다(45 는 같은 거리라 뺀다).
            for (const int x : {41, 42, 43, 44, 46, 47, 48, 49})
            {
                expects.push_back({AddMonster(nextId++, static_cast<float>(x), 20.0f + y),
                                   x < 45 ? west->GetUnitId() : east->GetUnitId()});
            }
            // 모두 쓰러진 사람·존 이동 중인 사람이 alive 보다 가깝다.
            for (const int x : {45, 46, 47, 48, 49})
            {
                expects.push_back({AddMonster(nextId++, static_cast<float>(x), 80.0f + y), alive->GetUnitId()});
            }
        }

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});
        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});
        _zone.SetUnitTickPool(nullptr);

        for (const auto& [monster, target] : expects)
        {
            const auto position = monster->GetPosition();
            EXPECT_EQ(monster->Get<MonsterAiComponent>()->GetTarget(), target)
                << monster->GetUnitId().Value() << " at (" << position.x << ", " << position.y << ")";
        }
    }

    TEST_F(AttackTest, HitMonsterChasesTheAttackerFromOutsideItsAggroRadius)
    {
        const auto player = AddPlayer(1, 50.0f, 50.0f);
        const auto monster = AddMonster(100, 65.0f, 50.0f);   // 15 떨어짐: 어그로 반경(12) 밖, 원거리 사거리(20) 안
        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});

        ASSERT_TRUE(Request(*player, monster->GetUnitId(), TestSupport::kRangedSkill, start));
        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});   // 적용 + 어그로 기록
        _zone.Tick(UnitTickContext{0, 0.1f, start + 200ms, &_zone});   // AI 가 어그로를 받아 쫓는다

        const auto ai = monster->Get<MonsterAiComponent>().RLock();
        EXPECT_EQ(ai->GetTarget(), player->GetUnitId());
        EXPECT_EQ(ai->GetLastActivity(), EMonsterActivity::Chase);
    }

    TEST_F(AttackTest, BeingHitWinsOverAPackCallInTheSameTick)
    {
        const auto attacker = AddPlayer(1, 50.0f, 50.0f);
        const auto called = AddPlayer(2, 90.0f, 90.0f);      // 동료가 부른 대상(멀리)
        const auto monster = AddMonster(100, 65.0f, 50.0f);   // 15 떨어짐: 원거리 사거리 안, 어그로 반경 밖
        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});

        ASSERT_TRUE(Request(*attacker, monster->GetUnitId(), TestSupport::kRangedSkill, start));
        _zone.RequestAssist(monster->GetUnitId(), called->GetUnitId());
        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});   // 적용(어그로) + 부름
        _zone.Tick(UnitTickContext{0, 0.1f, start + 200ms, &_zone});   // AI 가 대상을 고른다

        EXPECT_EQ(monster->Get<MonsterAiComponent>().RLock()->GetTarget(), attacker->GetUnitId());
    }

    // 부름을 받은 몬스터가 다시 부르면 반경을 넘어 줄줄이 퍼진다.
    TEST_F(AttackTest, PackCallReachesOnlyOneHop)
    {
        auto pack = kMonsterSpec;
        pack.ai = EMonsterAi::Pack;
        const auto addPack = [&](const int64_t id, const float x)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Common::Position{x, 50.0f}, pack);
            _zone.Units().AddUnit(monster);
            return monster;
        };
        const auto player = AddPlayer(1, 42.0f, 50.0f);   // 첫째만 어그로 반경(12) 안
        const auto first = addPack(100, 50.0f);
        const auto second = addPack(101, 65.0f);          // 첫째에서 15: 부름 반경(20) 안
        const auto third = addPack(102, 80.0f);           // 첫째에서 30: 밖, 둘째에서 15
        const auto targetOf = [](const Monster& monster) { return monster.Get<MonsterAiComponent>().RLock()->GetTarget(); };

        const auto start = Clock::now();
        for (int32_t tick = 0; tick < 5; ++tick)
        {
            _zone.Tick(UnitTickContext{0, 0.1f, start + tick * 100ms, &_zone});
        }

        EXPECT_EQ(targetOf(*first), player->GetUnitId());
        EXPECT_EQ(targetOf(*second), player->GetUnitId()) << "부름을 받았다";
        EXPECT_FALSE(targetOf(*third).IsValid()) << "부름을 받은 둘째는 다시 부르지 않는다";
    }

    // 광역은 독립 기술이라 자기 쿨다운 칸을 쓴다: 평소 공격(몬스터 기본 공격 칸)과 쿨다운이 섞이지 않는다.
    TEST_F(AttackTest, EnragedBossSlamsThenBitesOnItsOwnCooldown)
    {
        auto boss = kMonsterSpec;
        boss.ai = EMonsterAi::Boss;
        const auto player = AddPlayer(1, 53.0f, 50.0f);   // 3: 광역(8)·근거리 사거리(5) 안
        auto monster = std::make_shared<Monster>(UnitId{100}, Common::ZoneId{1}, Common::Position{50.0f, 50.0f}, boss);
        _zone.Units().AddUnit(monster);

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});   // 편입
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(boss.maxHp / 2 + 1, start);   // HP 절반 아래

        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});
        EXPECT_EQ(monster->Get<MonsterAiComponent>().RLock()->GetLastActivity(), EMonsterActivity::Slam);
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - boss.areaSkill.damage) << "광역 피해 = 광역 기술 수치";

        _zone.Tick(UnitTickContext{0, 0.1f, start + 200ms, &_zone});   // 광역은 쿨다운 -> 평소 공격(광폭화 x1.5)
        EXPECT_EQ(monster->Get<MonsterAiComponent>().RLock()->GetLastActivity(), EMonsterActivity::Attack);
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - boss.areaSkill.damage - boss.bite.damage * 3 / 2);
    }

    TEST_F(AttackTest, AreaAttackHitsEveryoneInsideOnceAndSharesOneCooldown)
    {
        const auto monster = AddMonster(100, 50.0f, 50.0f);
        const auto near1 = AddPlayer(1, 53.0f, 50.0f);   // 3
        const auto near2 = AddPlayer(2, 50.0f, 56.0f);   // 6
        const auto outside = AddPlayer(3, 70.0f, 50.0f);     // 20: 반경 밖
        const auto dead = AddPlayer(4, 52.0f, 50.0f);
        const auto now = Clock::now();
        (void)dead->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, now);
        const Common::SkillSpec area{.range = 8.0f, .cooldownMs = 1000, .damage = 10};
        const std::vector targets{monster->GetUnitId(), near1->GetUnitId(), near2->GetUnitId(), outside->GetUnitId(), dead->GetUnitId()};

        EXPECT_EQ(_zone.Combat().RequestArea(*monster, targets, TestSupport::kRangedSkill, area, now), 2);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 2u);
        EXPECT_EQ(_zone.Combat().RequestArea(*monster, targets, TestSupport::kRangedSkill, area, now + 999ms), 0) << "쿨다운은 한 번";

        _zone.Combat().Resolve(now);
        EXPECT_EQ(HpOf(*near1), kTestClassSpec.maxHp - 10);
        EXPECT_EQ(HpOf(*near2), kTestClassSpec.maxHp - 10);
        EXPECT_EQ(HpOf(*outside), kTestClassSpec.maxHp);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp) << "자기는 맞지 않는다";
    }

    // 대상이 없으면 쿨다운을 쓰지 않는다(UseIfHit). 보스 광역은 이 길이 아니라 AttackArea 가 대상 수를 먼저 본다.
    TEST_F(AttackTest, AreaAttackWithNobodyInsideKeepsTheCooldown)
    {
        const auto monster = AddMonster(100, 50.0f, 50.0f);
        const auto outside = AddPlayer(1, 70.0f, 50.0f);
        const auto inside = AddPlayer(2, 54.0f, 50.0f);
        const auto now = Clock::now();
        const Common::SkillSpec area{.range = 8.0f, .cooldownMs = 1000, .damage = 10};
        const std::vector outsideOnly{outside->GetUnitId()};
        const std::vector insideOnly{inside->GetUnitId()};

        EXPECT_EQ(_zone.Combat().RequestArea(*monster, outsideOnly, TestSupport::kRangedSkill, area, now), 0);
        EXPECT_EQ(_zone.Combat().RequestArea(*monster, insideOnly, TestSupport::kRangedSkill, area, now + 1ms), 1) << "쿨다운이 남아 있지 않다";
    }

    TEST_F(AttackTest, PackCallReachesOnlyTheSameKind)
    {
        auto pack = kMonsterSpec;
        pack.ai = EMonsterAi::Pack;
        auto otherKind = pack;
        otherKind.templateId = Common::MonsterTemplateId{2};
        const auto add = [&](const int64_t id, const float x, const MonsterSpec& spec)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Common::Position{x, 50.0f}, spec);
            _zone.Units().AddUnit(monster);
            return monster;
        };
        const auto player = AddPlayer(1, 42.0f, 50.0f);   // 첫째만 어그로 반경(12) 안
        const auto first = add(100, 50.0f, pack);
        const auto sameKind = add(101, 62.0f, pack);       // 첫째에서 12: 부름 반경(20) 안, 플레이어에서 20
        const auto other = add(102, 62.0f, otherKind);     // 같은 자리, 다른 종류
        const auto targetOf = [](const Monster& monster) { return monster.Get<MonsterAiComponent>().RLock()->GetTarget(); };

        const auto start = Clock::now();
        for (int32_t tick = 0; tick < 4; ++tick)
        {
            _zone.Tick(UnitTickContext{0, 0.1f, start + tick * 100ms, &_zone});
        }

        EXPECT_EQ(targetOf(*first), player->GetUnitId());
        EXPECT_EQ(targetOf(*sameKind), player->GetUnitId());
        EXPECT_FALSE(targetOf(*other).IsValid()) << "다른 종류는 부르지 않는다";
    }

    TEST_F(AttackTest, FarObserversSeeOnlyTheKillingHit)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);   // 칸 (0,0)
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto farWatcher = AddPlayer(2, 60.0f, 10.0f);   // 몬스터에서 두 칸 -> Far
        _zone.Tick(UnitTickContext{0, 0.1f, Clock::now(), &_zone});   // 격자에 편입

        std::vector<std::pair<int32_t, bool>> notified;   // (남은 HP, Far 관찰자가 받았나)
        _zone.SetFanoutObserverForTest([&](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                          const std::vector<byte>& payload)
        {
            if (packetId != PacketId::Z2CAttackNotify)
            {
                return;
            }
            Common::Z2CAttackNotify notify{};
            ASSERT_TRUE(Common::FromBytes(notify, payload));
            notified.emplace_back(notify.targetHp, std::ranges::contains(targets, farWatcher->GetClientSessionId()));
        });

        auto now = Clock::now();
        while (HpOf(*monster) > 0)
        {
            ASSERT_TRUE(Attack(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now));
            now += 5s;
        }

        ASSERT_GE(notified.size(), 2u);
        for (const auto& [hp, toFar] : notified | std::views::take(notified.size() - 1))
        {
            EXPECT_FALSE(toFar) << "HP " << hp << ": 피격은 Near 에만";
        }
        EXPECT_EQ(notified.back(), (std::pair<int32_t, bool>{0, true})) << "죽인 한 방은 Far 까지";
    }

    TEST_F(AttackTest, MonstersAreSpreadOverTheWholeZoneAwayFromTheEntryPoint)
    {
        const std::vector<const MonsterSpec*> monsters(16, &kMonsterSpec);
        _zone.SpawnMonsters(monsters);
        const auto& spawner = _zone.Spawner();
        ASSERT_EQ(spawner.GetSlotCount(), 16u);
        _zone.Tick(UnitTickContext{0, 0.1f, Clock::now(), &_zone});   // 편입

        // 존 [0,100) x [0,100), 가운데(입장 지점) (50,50). 4x4 칸에 하나씩.
        std::set<std::pair<int32_t, int32_t>> quarters;
        for (const auto index : std::views::iota(size_t{0}, spawner.GetSlotCount()))
        {
            const auto monster = _zone.Units().FindUnit(spawner.GetSlotUnit(index));
            ASSERT_TRUE(monster);
            const auto at = monster->GetPosition();
            EXPECT_TRUE(at.x > 0.0f && at.x < 100.0f && at.y > 0.0f && at.y < 100.0f) << "존 안";
            EXPECT_GT(std::hypot(at.x - 50.0f, at.y - 50.0f), kMonsterSpec.aggroRadius)
                << "입장하자마자 쫓기지 않는다";
            EXPECT_NE(std::fmod(at.x, AoiGrid::kCellSize), 0.0f) << "시야 칸 경계 위에 서지 않는다";
            EXPECT_NE(std::fmod(at.y, AoiGrid::kCellSize), 0.0f) << "시야 칸 경계 위에 서지 않는다";
            quarters.emplace(static_cast<int32_t>(at.x / 25.0f), static_cast<int32_t>(at.y / 25.0f));
        }
        EXPECT_EQ(quarters.size(), 16u) << "한곳에 모이지 않고 칸마다 하나";
    }

    TEST_F(AttackTest, DeadMonsterStaysAsACorpseThenIsReplacedByANewUnit)
    {
        // 존 1 에 종류 1·2·3 을 하나씩. 번갈아 섞여 자리 1 은 종류 2 다.
        GameData::LoadFromText("id,column,row,size\n1,0,0,200\n",
                               "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n"
                               "1,40,20,8,25,4,1200,4,3,1\n"
                               "2,60,18,12,35,5,1500,8,6,2\n"
                               "3,120,14,14,40,6,2000,15,12,3\n",
                               "zone,monster,count\n1,1,1\n1,2,1\n1,3,1\n", TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
        // 끝나면 전역을 비운다. 존(_zone)은 그 뒤에 파괴되지만 자리의 행 주소를 따라가지 않는다.
        struct UnloadAtEnd
        {
            UnloadAtEnd() = default;
            UnloadAtEnd(const UnloadAtEnd&) = delete;
            UnloadAtEnd& operator=(const UnloadAtEnd&) = delete;
            ~UnloadAtEnd() { GameData::Unload(); }
        } const unloadAtEnd;
        _zone.SpawnMonsters(GetGameData().Get<ZoneSpawnList>(Common::ZoneId{1})->monsters);
        const auto& spawner = _zone.Spawner();
        ASSERT_EQ(spawner.GetSlotCount(), 3u);

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});   // 편입
        const auto firstId = spawner.GetSlotUnit(1);
        const auto first = _zone.Units().FindUnit(firstId);
        ASSERT_TRUE(first);
        EXPECT_EQ(first->GetVariant(), 2) << "spawns.csv 의 종류를 번갈아 세운다";

        (void)first->Get<CombatComponent>().WLock()->TakeDamage(1000, start);
        _zone.Tick(UnitTickContext{0, 0.1f, start + 2s, &_zone});
        EXPECT_TRUE(_zone.Units().FindUnit(firstId)) << "시체로 남아 있다";

        _zone.Tick(UnitTickContext{0, 0.1f, start + 3s, &_zone});
        EXPECT_FALSE(_zone.Units().FindUnit(firstId)) << "시체를 치웠다";
        EXPECT_FALSE(_zone.Aoi()->Contains(firstId)) << "시야에서도 빠졌다";
        EXPECT_FALSE(spawner.GetSlotUnit(1).IsValid());

        _zone.Tick(UnitTickContext{0, 0.1f, start + 7999ms, &_zone});
        EXPECT_FALSE(spawner.GetSlotUnit(1).IsValid()) << "다시 세우기 전";
        _zone.Tick(UnitTickContext{0, 0.1f, start + 8s, &_zone});
        const auto secondId = spawner.GetSlotUnit(1);
        ASSERT_TRUE(secondId.IsValid());
        EXPECT_NE(secondId, firstId) << "같은 객체를 되살리지 않고 새 unitId 로 세운다";
        const auto second = _zone.Units().FindUnit(secondId);
        ASSERT_TRUE(second);
        EXPECT_FALSE(second->IsDead());
        EXPECT_EQ(second->GetVariant(), 2) << "같은 자리엔 같은 종류가 다시 선다";
        EXPECT_EQ(spawner.GetSpawnedTotal(), 4u);
        EXPECT_EQ(spawner.GetDespawnedTotal(), 1u);
    }

    TEST_F(AttackTest, SlotWithItsOwnRespawnComesBackOnItsOwnTimeAndOthersKeepTheDefault)
    {
        _zone.SpawnMonsterAt(kMonsterSpec, Common::Position{20.0f, 20.0f}, std::chrono::milliseconds{1000});   // 자리 0: 1초
        _zone.SpawnMonsterAt(kMonsterSpec, Common::Position{80.0f, 80.0f});                                   // 자리 1: 기본
        const auto& spawner = _zone.Spawner();
        ASSERT_EQ(spawner.GetSlotCount(), 2u);

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});   // 편입
        const auto fastId = spawner.GetSlotUnit(0);
        const auto slowId = spawner.GetSlotUnit(1);
        for (const auto id : {fastId, slowId})
        {
            (void)_zone.Units().FindUnit(id)->Get<CombatComponent>().WLock()->TakeDamage(1000, start);
        }
        _zone.Tick(UnitTickContext{0, 0.1f, start + 3s, &_zone});   // 시체 3초 -> 둘 다 치운다
        ASSERT_FALSE(spawner.GetSlotUnit(0).IsValid());
        ASSERT_FALSE(spawner.GetSlotUnit(1).IsValid());

        _zone.Tick(UnitTickContext{0, 0.1f, start + 3999ms, &_zone});
        EXPECT_FALSE(spawner.GetSlotUnit(0).IsValid()) << "1초가 되기 전";
        _zone.Tick(UnitTickContext{0, 0.1f, start + 4s, &_zone});
        EXPECT_TRUE(spawner.GetSlotUnit(0).IsValid()) << "자기 값(1초) 뒤에 다시 선다";
        EXPECT_NE(spawner.GetSlotUnit(0), fastId);
        EXPECT_FALSE(spawner.GetSlotUnit(1).IsValid()) << "기본 자리는 아직(5초)";

        _zone.Tick(UnitTickContext{0, 0.1f, start + 7999ms, &_zone});
        EXPECT_FALSE(spawner.GetSlotUnit(1).IsValid());
        _zone.Tick(UnitTickContext{0, 0.1f, start + 8s, &_zone});
        EXPECT_TRUE(spawner.GetSlotUnit(1).IsValid()) << "기본 5초 뒤";
    }

    // 학살 숲(spawns.csv corpse_ms 0·respawn_ms 0): 죽은 다음 틱에 치우고 그다음 틱에 새로 선다.
    TEST_F(AttackTest, SlotWithZeroCorpseAndRespawnIsReplacedOnTheNextTwoTicks)
    {
        _zone.SpawnMonsterAt(kMonsterSpec, Common::Position{20.0f, 20.0f}, std::chrono::milliseconds{0}, std::chrono::milliseconds{0});
        _zone.SpawnMonsterAt(kMonsterSpec, Common::Position{80.0f, 80.0f}, std::chrono::milliseconds{0});   // 시체는 기본 3초
        const auto& spawner = _zone.Spawner();

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});   // 편입
        const auto fastId = spawner.GetSlotUnit(0);
        const auto slowId = spawner.GetSlotUnit(1);
        for (const auto id : {fastId, slowId})
        {
            (void)_zone.Units().FindUnit(id)->Get<CombatComponent>().WLock()->TakeDamage(1000, start);
        }

        _zone.Tick(UnitTickContext{0, 0.1f, start + 50ms, &_zone});
        EXPECT_FALSE(_zone.Units().FindUnit(fastId)) << "시체 0 = 다음 틱에 치운다";
        EXPECT_TRUE(_zone.Units().FindUnit(slowId)) << "기본 자리는 시체로 남는다";
        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});
        ASSERT_TRUE(spawner.GetSlotUnit(0).IsValid()) << "부활 0 = 그다음 틱에 새로 선다";
        EXPECT_NE(spawner.GetSlotUnit(0), fastId);
        EXPECT_EQ(spawner.GetSlotUnit(1), slowId) << "기본 자리는 아직 그 시체";
    }

    // 실제 길: 틱 안 Resolve 가 죽이면 죽은 시각 = 그 틱 시각이다. 시체 0 이어도 그 틱에는 남아야 처치 통지가 사라짐보다 먼저 나간다.
    TEST_F(AttackTest, SlotWithZeroCorpseKeepsTheCorpseForTheTickItWasKilledInByResolve)
    {
        _zone.SpawnMonsterAt(kMonsterSpec, Common::Position{20.0f, 20.0f}, std::chrono::milliseconds{0}, std::chrono::milliseconds{0});
        const auto player = AddPlayer(1, 22.0f, 20.0f);
        const auto& spawner = _zone.Spawner();

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.05f, start, &_zone});   // 편입
        const auto monsterId = spawner.GetSlotUnit(0);
        ASSERT_TRUE(_zone.Units().FindUnit(monsterId));

        const Common::SkillSpec lethal{.range = 5.0f, .cooldownMs = 0, .damage = 1000};
        const auto killedAt = start + 50ms;
        ASSERT_TRUE(_zone.Combat().Request(*player, monsterId, TestSupport::kMeleeSkill, lethal, killedAt));
        _zone.Tick(UnitTickContext{0, 0.05f, killedAt, &_zone});   // Resolve 가 이 틱 시각으로 죽인다
        const auto corpse = _zone.Units().FindUnit(monsterId);
        ASSERT_TRUE(corpse) << "죽은 그 틱에는 시체로 남는다";
        EXPECT_TRUE(corpse->IsDead());
        EXPECT_TRUE(_zone.Aoi()->Contains(monsterId));

        _zone.Tick(UnitTickContext{0, 0.05f, killedAt + 50ms, &_zone});
        EXPECT_FALSE(_zone.Units().FindUnit(monsterId)) << "다음 틱에 치운다";
        EXPECT_FALSE(_zone.Aoi()->Contains(monsterId));
        _zone.Tick(UnitTickContext{0, 0.05f, killedAt + 100ms, &_zone});
        ASSERT_TRUE(spawner.GetSlotUnit(0).IsValid()) << "부활 0 = 그다음 틱에 새로 선다";
        EXPECT_NE(spawner.GetSlotUnit(0), monsterId);
    }

    TEST_F(AttackTest, ZoneTickPutsUnitsOnTheGridAndRevivesDeadPlayers)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 90.0f, 90.0f);   // 멀리 둬서 AI 가 움직이지 않게

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});
        EXPECT_TRUE(_zone.Aoi()->Contains(player->GetUnitId())) << "편입된 틱에 격자에도 올라간다";
        EXPECT_TRUE(_zone.Aoi()->Contains(monster->GetUnitId()));

        (void)player->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, start);
        _zone.Tick(UnitTickContext{0, 0.1f, start + 2s, &_zone});
        EXPECT_TRUE(player->IsDead());
        _zone.Tick(UnitTickContext{0, 0.1f, start + std::chrono::milliseconds{Common::kPlayerRespawnMs}, &_zone});
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp) << "제자리에서 다시 일어난다";

        ASSERT_TRUE(_zone.Units().RemoveUnit(player->GetUnitId()));
        _zone.Tick(UnitTickContext{0, 0.1f, start + 4s, &_zone});
        EXPECT_FALSE(_zone.Aoi()->Contains(player->GetUnitId())) << "나간 틱에 격자에서도 빠진다";
    }

    TEST_F(AttackTest, HitFromAnAttackerKilledEarlierInTheSameResolveIsDropped)
    {
        const auto first = AddPlayer(1, 10.0f, 10.0f);
        const auto second = AddPlayer(2, 12.0f, 10.0f);
        const auto now = Clock::now();
        const Common::SkillSpec lethal{.range = 5.0f, .cooldownMs = 0, .damage = 1000};

        ASSERT_TRUE(_zone.Combat().Request(*first, second->GetUnitId(), TestSupport::kMeleeSkill, lethal, now));
        ASSERT_TRUE(_zone.Combat().Request(*second, first->GetUnitId(), TestSupport::kMeleeSkill, lethal, now)) << "판정 때는 둘 다 살아 있다";

        _zone.Combat().Resolve(now);
        EXPECT_TRUE(second->IsDead());
        EXPECT_FALSE(first->IsDead()) << "먼저 죽은 공격자의 적중은 들어가지 않는다";
    }

    // 옛 존에서 내 HP 0 인 피격 통지가 존 이동 뒤에 나가는 길이 없다: 존 이동을 시작한 틱의 타격은 버리고(유닛 틱 -> Resolve 순서),
    // 쓰러진 사람은 존 이동을 시작하지 않는다.
    TEST_F(AttackTest, NoLethalHitNoticeFollowsAZoneCrossing)
    {
        const auto crossing = AddPlayer(1, 95.0f, 10.0f);
        const auto dying = AddPlayer(2, 95.0f, 60.0f);
        const auto monster = AddMonster(100, 93.0f, 10.0f);
        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.05f, start, &_zone});   // 편입

        std::vector<Common::Z2CAttackNotify> attacks;
        _zone.SetFanoutObserverForTest([&](const std::vector<Core::SessionId>&, const PacketId id, const std::vector<byte>& payload)
        {
            Common::Z2CAttackNotify notify;
            if (id == PacketId::Z2CAttackNotify && Common::FromBytes(notify, payload))
            {
                attacks.push_back(notify);
            }
        });
        const Common::SkillSpec lethal{.range = 5.0f, .cooldownMs = 0, .damage = 1000};

        const auto hpBefore = HpOf(*crossing);
        ASSERT_TRUE(_zone.Combat().Request(*monster, crossing->GetUnitId(), TestSupport::kMeleeSkill, lethal, start + 50ms));
        crossing->Get<MoveComponent>().WLock()->RequestMove(105.0f, 10.0f);
        _zone.Tick(UnitTickContext{0, 0.05f, start + 50ms, &_zone});
        ASSERT_TRUE(crossing->IsCrossingZone());
        EXPECT_EQ(HpOf(*crossing), hpBefore) << "존 이동을 시작한 틱의 타격은 버린다";
        EXPECT_FALSE(std::ranges::any_of(attacks, [&](const auto& notify) { return notify.target == crossing->GetUnitId(); }));
        EXPECT_EQ(_zone.TakeCrossings().size(), 1u);

        (void)dying->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, start + 50ms);
        dying->Get<MoveComponent>().WLock()->RequestMove(105.0f, 60.0f);
        _zone.Tick(UnitTickContext{0, 0.05f, start + 100ms, &_zone});
        EXPECT_FALSE(dying->IsCrossingZone()) << "쓰러진 사람은 존 이동을 시작하지 않는다";
        EXPECT_TRUE(_zone.TakeCrossings().empty());
    }

    TEST_F(AttackTest, MoveRequestedBeforeDeathIsNotAppliedAfterIt)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.05f, start, &_zone});

        player->Get<MoveComponent>().WLock()->RequestMove(20.0f, 10.0f);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, start);
        _zone.Tick(UnitTickContext{0, 0.05f, start + 50ms, &_zone});
        EXPECT_EQ(player->GetPosition().x, 10.0f) << "죽은 사람은 제자리다";

        _zone.Tick(UnitTickContext{0, 0.05f, start + std::chrono::milliseconds{Common::kPlayerRespawnMs}, &_zone});
        ASSERT_FALSE(player->IsDead());
        _zone.Tick(UnitTickContext{0, 0.05f, start + std::chrono::milliseconds{Common::kPlayerRespawnMs} + 50ms, &_zone});
        EXPECT_EQ(player->GetPosition().x, 10.0f) << "죽기 전 요청이 부활 뒤에 적용되지도 않는다";
    }
}
