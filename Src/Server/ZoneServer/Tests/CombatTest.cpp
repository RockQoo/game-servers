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
        EXPECT_FALSE(first->isKilled);

        const auto second = combat.TakeDamage(20, now);
        ASSERT_TRUE(second);
        EXPECT_EQ(second->damage, 10) << "남은 만큼만 깎인다";
        EXPECT_TRUE(second->isKilled);

        EXPECT_FALSE(combat.TakeDamage(20, now).has_value()) << "죽은 대상은 더 맞지 않는다";
    }

    // 회피 무적은 판정 시각으로 잰다. 쿨다운은 받은 시각이 흔들리는 만큼(200ms) 일찍 와도 받는다.
    TEST(CombatComponentTest, DodgeBlocksHitsForItsWindowAndWaitsForItsCooldown)
    {
        CombatComponent combat(30, std::nullopt);
        const auto now = Clock::now();

        ASSERT_TRUE(combat.TryBeginDodge(now));
        const auto blocked = combat.TakeDamage(20, now + 399ms);
        ASSERT_TRUE(blocked);
        EXPECT_TRUE(blocked->isDodged);
        EXPECT_EQ(blocked->hpAfter, 30);
        EXPECT_FALSE(combat.TakeDamage(20, now + 400ms)->isDodged);

        EXPECT_FALSE(combat.TryBeginDodge(now + 799ms));
        EXPECT_TRUE(combat.TryBeginDodge(now + 800ms));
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
                    kills += hit->isKilled ? 1 : 0;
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
        EXPECT_EQ(combat.TryBeginSkill(spec.id, spec, now + 1ms).error(), Common::EAttackReject::Cooldown)
            << "쿨다운이 MP 보다 먼저";
        EXPECT_EQ(combat.TryBeginSkill(spec.id, spec, now + 600ms).error(), Common::EAttackReject::NotEnoughMp);
        EXPECT_TRUE(combat.IsSkillReady(spec.id, now + 600ms)) << "MP 거절은 쿨다운을 쓰지 않는다";
        EXPECT_EQ(combat.GetMpView().mp, 4);

        spec.mpCost = 4;
        EXPECT_TRUE(combat.TryBeginSkill(spec.id, spec, now + 600ms)) << "딱 맞으면 쓴다";
        EXPECT_EQ(combat.GetMpView().mp, 0);

        // 몬스터·max_mp 0 직업
        CombatComponent noMp(100, 3000ms);
        spec.mpCost = 50;
        EXPECT_TRUE(noMp.TryBeginSkill(spec.id, spec, now)) << "MP 를 쓰지 않는 유닛은 비용을 보지 않는다";
    }

    class AttackTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] Player::SPtr AddPlayer(const int64_t id, const float x, const float y,
                                                        const ClassSpec& classSpec = kTestClassSpec)
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, Common::ZoneId{1}, x, y, classSpec);
            (void)_zone.Units().TryAddUnit(player);
            return player;
        }

        [[nodiscard]] Monster::SPtr AddMonster(const int64_t id, const float x, const float y)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Common::Position{x, y});
            (void)_zone.Units().TryAddUnit(monster);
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
        ASSERT_TRUE(_zone.Combat().Request(*second, monster->GetUnitId(), TestSupport::kMeleeSkill, lethal, now))
            << "판정 때는 둘 다 살아 있다";
        ASSERT_TRUE(_zone.Combat().Request(*first, leaving->GetUnitId(), TestSupport::kRangedSkill, lethal, now));
        ASSERT_TRUE(_zone.Units().TryRemoveUnit(leaving->GetUnitId()));

        _zone.Combat().Resolve(now);
        EXPECT_TRUE(monster->IsDead());
        EXPECT_EQ(HpOf(*monster), 0) << "두 번째 적중은 죽은 대상이라 버려진다";
        EXPECT_FALSE(leaving->IsDead()) << "떠난 대상은 맞지 않는다";
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u);
    }

    TEST_F(AttackTest, RangeDecidesWhichSkillReaches)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        // 12 떨어져 있다
        const auto monster = AddMonster(100, 22.0f, 10.0f);
        const auto now = Clock::now();

        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now).error(),
                  EAttackReject::OutOfRange);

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

        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now).error(),
                  EAttackReject::OutOfRange);
        monster->Get<MoveComponent>().WLock()->Teleport(25.0f, 10.0f);
        EXPECT_TRUE(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now)) << "헛손질은 쿨다운을 태우지 않는다";
        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kRangedSkill, now + 999ms).error(),
                  EAttackReject::Cooldown);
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
        EXPECT_EQ(Attack(*player, monster->GetUnitId(), TestSupport::kMeleeSkill, now).error(),
                  EAttackReject::TargetDead);
        EXPECT_EQ(Attack(*monster, player->GetUnitId(), TestSupport::kMeleeSkill, now).error(),
                  EAttackReject::AttackerDead);
    }

    TEST_F(AttackTest, PacketWithUnknownSkillIsRejectedBeforeAnyRule)
    {
        PlayerPacketDispatcher dispatcher;
        CombatComponent::RegisterHandlers(dispatcher);
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);

        const auto send = [&](const uint8_t skill, const float aimX = 1.0f)
        {
            Core::ByteWriter writer;
            writer << monster->GetUnitId() << skill << aimX << 0.0f;
            const auto payloadBytes = writer.Data();
            dispatcher.Dispatch(PacketId::C2ZAttack, PlayerContext{*player, _zone, PacketId::C2ZAttack, payloadBytes},
                                payloadBytes);
        };

        send(7);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u) << "없는 기술";
        send(TestSupport::kMeleeSkill.Value(), std::numeric_limits<float>::quiet_NaN());
        send(TestSupport::kMeleeSkill.Value(), 0.0f);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u) << "보는 방향이 NaN·0 이면 BadAim(쿨다운도 쓰지 않는다)";
        send(TestSupport::kMeleeSkill.Value());
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 1u);
        _zone.Combat().Resolve(Clock::now());
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - kTestClassSpec.BasicAttack().damage);
    }

    TEST_F(AttackTest, MonsterFindsANearbyPlayerThroughTheGridAndBitesOnItsTick)
    {
        const auto player = AddPlayer(1, 53.0f, 50.0f);
        // 3 떨어짐: 어그로·사거리 안
        const auto monster = AddMonster(100, 50.0f, 50.0f);
        const auto ai = [&] { return monster->Get<MonsterAiComponent>().RLock(); };

        const auto start = Clock::now();
        // 편입 + 격자에 올림(몬스터는 아직 틱을 안 받았다)
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp);

        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});
        EXPECT_EQ(ai()->GetLastActivity(), EMonsterActivity::Attack);
        EXPECT_EQ(ai()->GetTarget(), player->GetUnitId());
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - kMonsterSpec.bite.damage) << "몬스터의 판정은 같은 틱 끝에 적용된다";

        _zone.Tick(UnitTickContext{0, 0.1f, start + 200ms, &_zone});
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - kMonsterSpec.bite.damage) << "쿨다운 중";
        _zone.Tick(
            UnitTickContext{0, 0.1f, start + 100ms + std::chrono::milliseconds{kMonsterSpec.bite.cooldownMs}, &_zone});
        EXPECT_EQ(HpOf(*player), kTestClassSpec.maxHp - 2 * kMonsterSpec.bite.damage);
    }

    TEST_F(AttackTest, AreaAttackHitsEveryoneInsideOnceAndSharesOneCooldown)
    {
        const auto monster = AddMonster(100, 50.0f, 50.0f);
        // 3
        const auto near1 = AddPlayer(1, 53.0f, 50.0f);
        // 6
        const auto near2 = AddPlayer(2, 50.0f, 56.0f);
        // 20: 반경 밖
        const auto outside = AddPlayer(3, 70.0f, 50.0f);
        const auto dead = AddPlayer(4, 52.0f, 50.0f);
        const auto now = Clock::now();
        (void)dead->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, now);
        const Common::SkillSpec area{.range = 8.0f, .cooldownMs = 1000, .damage = 10};
        const std::vector targets{monster->GetUnitId(), near1->GetUnitId(), near2->GetUnitId(), outside->GetUnitId(),
                                  dead->GetUnitId()};

        EXPECT_EQ(_zone.Combat().RequestArea(*monster, targets, TestSupport::kRangedSkill, area, now), 2);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 2u);
        EXPECT_EQ(_zone.Combat().RequestArea(*monster, targets, TestSupport::kRangedSkill, area, now + 999ms), 0)
            << "쿨다운은 한 번";

        _zone.Combat().Resolve(now);
        EXPECT_EQ(HpOf(*near1), kTestClassSpec.maxHp - 10);
        EXPECT_EQ(HpOf(*near2), kTestClassSpec.maxHp - 10);
        EXPECT_EQ(HpOf(*outside), kTestClassSpec.maxHp);
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp) << "자기는 맞지 않는다";
    }

    // 몬스터만 옮긴다: 공격자 반대쪽으로 밀고, 끌어당기기는 공격자 앞에서 멈추고, 존 밖으로는 내보내지 않는다.
    TEST_F(AttackTest, KnockbackMovesOnlyTheMonsterAndKeepsItInTheZone)
    {
        const auto player = AddPlayer(1, 50.0f, 50.0f);
        const auto edgePlayer = AddPlayer(2, 50.0f, 96.0f);
        const auto pushed = AddMonster(100, 53.0f, 50.0f);
        const auto pulled = AddMonster(101, 50.0f, 46.0f);
        const auto atEdge = AddMonster(102, 50.0f, 98.0f);
        const auto now = Clock::now();
        const Common::SkillSpec push{.range = 5.0f, .cooldownMs = 0, .damage = 1, .knockback = 8.0f};
        const Common::SkillSpec pull{.range = 5.0f, .cooldownMs = 0, .damage = 1, .knockback = -20.0f};

        ASSERT_TRUE(_zone.Combat().Request(*player, pushed->GetUnitId(), TestSupport::kMeleeSkill, push, now));
        ASSERT_TRUE(_zone.Combat().Request(*player, pulled->GetUnitId(), TestSupport::kRangedSkill, pull, now));
        ASSERT_TRUE(_zone.Combat().Request(*edgePlayer, atEdge->GetUnitId(), TestSupport::kMeleeSkill, push, now));
        _zone.Combat().Resolve(now);

        EXPECT_FLOAT_EQ(pushed->GetPosition().x, 61.0f);
        EXPECT_FLOAT_EQ(pulled->GetPosition().y, 47.0f) << "공격자 3 앞에서 멈춘다";
        EXPECT_LT(atEdge->GetPosition().y, 100.0f) << "존 끝(반열린 구간) 안";
        EXPECT_FLOAT_EQ(player->GetPosition().x, 50.0f);
    }

    // 밀린 플레이어: 옛 자리 기준으로 날아오던 이동은 버리고, 밀린 좌표를 되보내면 다시 받는다.
    TEST_F(AttackTest, KnockedPlayerDropsMovesUntilItEchoesTheNewPosition)
    {
        const auto attacker = AddPlayer(1, 50.0f, 50.0f);
        const auto target = AddPlayer(2, 53.0f, 50.0f);
        const auto now = Clock::now();
        const Common::SkillSpec push{.range = 5.0f, .cooldownMs = 0, .damage = 1, .knockback = 8.0f};

        ASSERT_TRUE(_zone.Combat().Request(*attacker, target->GetUnitId(), TestSupport::kMeleeSkill, push, now));
        _zone.Combat().Resolve(now);
        ASSERT_FLOAT_EQ(target->GetPosition().x, 61.0f);

        auto move = [&](const float x, const Clock::time_point at)
        {
            return target->Get<MoveComponent>().WLock()->TryRequestMove(
                MoveComponent::MoveRequest{.to = {x, 50.0f}, .moveSpeed = kTestClassSpec.moveSpeed, .now = at},
                ZoneLimits{});
        };
        const auto stale = move(54.0f, now + 50ms);
        ASSERT_FALSE(stale);
        EXPECT_TRUE(stale.error().isSilent) << "보정을 보내지 않고 버린다";
        EXPECT_TRUE(move(61.0f, now + 100ms)) << "밀린 좌표 되보내기";
        EXPECT_TRUE(move(62.0f, now + 150ms));
    }

    // 리뷰 G1(R3·C1-01): 실제로 옮기지 않은 넉백(끌기 대상이 이미 3 안)은 knockTo == targetAt 이라 클라이언트가 되보내지 않는다.
    TEST_F(AttackTest, PullThatDoesNotMoveThePlayerKeepsAcceptingMoves)
    {
        const auto attacker = AddPlayer(1, 50.0f, 50.0f);
        const auto target = AddPlayer(2, 52.0f, 50.0f);
        const auto now = Clock::now();
        const Common::SkillSpec pull{.range = 5.0f, .cooldownMs = 0, .damage = 1, .knockback = -6.0f};

        ASSERT_TRUE(_zone.Combat().Request(*attacker, target->GetUnitId(), TestSupport::kMeleeSkill, pull, now));
        _zone.Combat().Resolve(now);
        ASSERT_FLOAT_EQ(target->GetPosition().x, 52.0f);

        const MoveComponent::MoveRequest request{
            .to = {52.5f, 50.0f}, .moveSpeed = kTestClassSpec.moveSpeed, .now = now + 50ms};
        const auto moved = target->Get<MoveComponent>().WLock()->TryRequestMove(request, ZoneLimits{});
        EXPECT_TRUE(moved) << "안 밀렸으면 평소 이동을 받는다";
    }

    TEST_F(AttackTest, HitFromAnAttackerKilledEarlierInTheSameResolveIsDropped)
    {
        const auto first = AddPlayer(1, 10.0f, 10.0f);
        const auto second = AddPlayer(2, 12.0f, 10.0f);
        const auto now = Clock::now();
        const Common::SkillSpec lethal{.range = 5.0f, .cooldownMs = 0, .damage = 1000};

        ASSERT_TRUE(_zone.Combat().Request(*first, second->GetUnitId(), TestSupport::kMeleeSkill, lethal, now));
        ASSERT_TRUE(_zone.Combat().Request(*second, first->GetUnitId(), TestSupport::kMeleeSkill, lethal, now))
            << "판정 때는 둘 다 살아 있다";

        _zone.Combat().Resolve(now);
        EXPECT_TRUE(second->IsDead());
        EXPECT_FALSE(first->IsDead()) << "먼저 죽은 공격자의 적중은 들어가지 않는다";
    }

    // 훈련장(training_areas.csv) 안에서 맞은 플레이어는 허수아비처럼 다시 차고, 밖으로 나가면 평소대로 쓰러진다.
    TEST_F(AttackTest, PlayerInsideATrainingAreaRefillsInsteadOfDying)
    {
        _zone.SetTrainingAreas({Common::ZoneRect{0.0f, 20.0f, 0.0f, 20.0f}});
        const auto inside = AddPlayer(1, 10.0f, 10.0f);
        const auto outside = AddPlayer(2, 30.0f, 10.0f);
        const auto attacker = AddPlayer(3, 20.0f, 10.0f);
        const auto now = Clock::now();
        const Common::SkillSpec lethal{.range = 15.0f, .cooldownMs = 0, .damage = 1000};

        ASSERT_TRUE(_zone.Combat().Request(*attacker, inside->GetUnitId(), TestSupport::kMeleeSkill, lethal, now));
        ASSERT_TRUE(_zone.Combat().Request(*attacker, outside->GetUnitId(), TestSupport::kMeleeSkill, lethal, now));
        _zone.Combat().Resolve(now);

        EXPECT_FALSE(inside->IsDead());
        EXPECT_EQ(HpOf(*inside), kTestClassSpec.maxHp);
        EXPECT_TRUE(outside->IsDead());
    }

    // 옛 존에서 내 HP 0 인 피격 통지가 존 이동 뒤에 나가는 길이 없다: 존 이동을 시작한 틱의 타격은 버리고(유닛 틱 -> Resolve 순서),
    // 쓰러진 사람은 존 이동을 시작하지 않는다.
    TEST_F(AttackTest, NoLethalHitNoticeFollowsAZoneCrossing)
    {
        const auto crossing = AddPlayer(1, 95.0f, 10.0f);
        const auto dying = AddPlayer(2, 95.0f, 60.0f);
        const auto monster = AddMonster(100, 93.0f, 10.0f);
        const auto start = Clock::now();
        // 편입
        _zone.Tick(UnitTickContext{0, 0.05f, start, &_zone});

        std::vector<Common::Z2CAttackNotify> attacks;
        _zone.SetFanoutObserverForTest(
            [&](const std::vector<Core::SessionId>&, const PacketId id, const std::vector<byte>& payloadBytes)
        {
            Common::Z2CAttackNotify notify;
            if (id == PacketId::Z2CAttackNotify && Common::TryFromBytes(notify, payloadBytes))
            {
                attacks.push_back(notify);
            }
        });
        const Common::SkillSpec lethal{.range = 5.0f, .cooldownMs = 0, .damage = 1000};

        const auto hpBefore = HpOf(*crossing);
        ASSERT_TRUE(
            _zone.Combat().Request(*monster, crossing->GetUnitId(), TestSupport::kMeleeSkill, lethal, start + 50ms));
        crossing->Get<MoveComponent>().WLock()->RequestMove(105.0f, 10.0f);
        _zone.Tick(UnitTickContext{0, 0.05f, start + 50ms, &_zone});
        ASSERT_TRUE(crossing->IsCrossingZone());
        EXPECT_EQ(HpOf(*crossing), hpBefore) << "존 이동을 시작한 틱의 타격은 버린다";
        EXPECT_FALSE(std::ranges::any_of(attacks, [&](const auto& notify)
        {
            return notify.target == crossing->GetUnitId();
        }));
        EXPECT_EQ(_zone.TakeCrossings().size(), 1u);

        (void)dying->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, start + 50ms);
        dying->Get<MoveComponent>().WLock()->RequestMove(105.0f, 60.0f);
        _zone.Tick(UnitTickContext{0, 0.05f, start + 100ms, &_zone});
        EXPECT_FALSE(dying->IsCrossingZone()) << "쓰러진 사람은 존 이동을 시작하지 않는다";
        EXPECT_TRUE(_zone.TakeCrossings().empty());
    }

}
