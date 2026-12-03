#include <gtest/gtest.h>

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Player/PlayerContext.h"
#include "Player/PlayerCombat.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Packet/BinaryWriter.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 전투 판정. HP 깎기의 동시성은 CombatModel 만으로, 규칙(사거리·쿨다운·생존·자기 자신)은 실제 Zone 과
// 플레이어가 보내는 패킷 바이트로 본다. 통지는 BROADCAST 레인이 없어(테스트) 나가지 않는다.
namespace
{
    using namespace std::chrono_literals;
    using Clock = CombatModel::Clock;
    using Common::EAttackReject;
    using Common::ESkill;
    using Common::UnitId;

    TEST(CombatModelTest, DamageStopsAtZeroAndOnlyTheKillingHitSaysKilled)
    {
        CombatModel combat(30);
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

    TEST(CombatModelTest, ConcurrentHitsKillExactlyOnce)
    {
        // 여러 레인이 같은 대상을 동시에 때리는 상황. 깎인 양의 합이 최대 HP 와 같고, 죽인 공격은 하나뿐이어야 한다.
        constexpr int32_t kMaxHp = 10'000;
        CombatModel combat(kMaxHp);
        std::atomic<int32_t> totalDamage{0};
        std::atomic<int32_t> kills{0};

        std::vector<std::jthread> threads;
        for (int32_t index = 0; index < 8; ++index)
        {
            threads.emplace_back([&]
            {
                while (const auto hit = combat.TakeDamage(7, Clock::now()))
                {
                    totalDamage += hit->damage;
                    kills += hit->killed ? 1 : 0;
                }
            });
        }
        threads.clear();

        EXPECT_EQ(totalDamage.load(), kMaxHp);
        EXPECT_EQ(kills.load(), 1);
        EXPECT_TRUE(combat.IsDead());
    }

    TEST(CombatModelTest, ReviveWaitsForTheDelayAndCooldownBlocksUntilReady)
    {
        CombatModel combat(10);
        const auto diedAt = Clock::now();
        (void)combat.TakeDamage(10, diedAt);

        EXPECT_FALSE(combat.CanRevive(diedAt + 2999ms, 3000ms));
        EXPECT_TRUE(combat.CanRevive(diedAt + 3000ms, 3000ms));
        combat.Revive();
        EXPECT_EQ(combat.GetHp(), 10);
        EXPECT_FALSE(combat.CanRevive(diedAt + 9000ms, 3000ms)) << "살아 있으면 부활할 것이 없다";

        const auto now = Clock::now();
        EXPECT_TRUE(combat.TryUseSkill(ESkill::Melee, now, 600ms));
        EXPECT_FALSE(combat.TryUseSkill(ESkill::Melee, now + 599ms, 600ms));
        EXPECT_TRUE(combat.TryUseSkill(ESkill::Ranged, now + 1ms, 1000ms)) << "쿨다운은 기술마다 따로다";
        EXPECT_TRUE(combat.TryUseSkill(ESkill::Melee, now + 600ms, 600ms));
    }

    class AttackTest : public ::testing::Test
    {
    protected:
        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y)
        {
            auto player = std::make_shared<Player>(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                   Common::PlayerId{id}, Common::ZoneId{1}, x, y,
                                                   std::make_shared<MailModel::RwLocked>(std::vector<Common::MailInfo>{}),
                                                   std::vector<Common::CurrencyInfo>{});
            _zone.Units().AddUnit(player);
            return player;
        }

        [[nodiscard]] std::shared_ptr<Monster> AddMonster(const int64_t id, const float x, const float y)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Common::Position{x, y});
            _zone.Units().AddUnit(monster);
            return monster;
        }

        [[nodiscard]] std::expected<Common::Z2CAttackNotify, EAttackReject>
        Attack(Unit& attacker, const UnitId target, const ESkill skill, const Clock::time_point now)
        {
            return _zone.ResolveAttack(attacker, target, skill, *Common::SkillOf(skill), now);
        }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
    };

    TEST_F(AttackTest, RangeDecidesWhichSkillReaches)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 22.0f, 10.0f);   // 12 떨어져 있다
        const auto now = Clock::now();

        EXPECT_EQ(Attack(*player, monster->GetUnitId(), ESkill::Melee, now).error(), EAttackReject::OutOfRange);

        const auto hit = Attack(*player, monster->GetUnitId(), ESkill::Ranged, now);
        ASSERT_TRUE(hit);
        EXPECT_EQ(hit->damage, Common::SkillOf(ESkill::Ranged)->damage);
        EXPECT_EQ(monster->Combat().GetHp(), kMonsterSpec.maxHp - hit->damage);
        EXPECT_EQ(monster->GetBrain().GetTarget(), UnitId{}) << "어그로는 다음 틱에 두뇌가 받아 간다";
    }

    TEST_F(AttackTest, OutOfRangeDoesNotBurnTheCooldown)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 40.0f, 10.0f);
        const auto now = Clock::now();

        EXPECT_EQ(Attack(*player, monster->GetUnitId(), ESkill::Ranged, now).error(), EAttackReject::OutOfRange);
        monster->Move().WLock()->Teleport(25.0f, 10.0f);
        EXPECT_TRUE(Attack(*player, monster->GetUnitId(), ESkill::Ranged, now)) << "헛손질은 쿨다운을 태우지 않는다";
        EXPECT_EQ(Attack(*player, monster->GetUnitId(), ESkill::Ranged, now + 999ms).error(), EAttackReject::Cooldown);
        EXPECT_TRUE(Attack(*player, monster->GetUnitId(), ESkill::Ranged, now + 1000ms));
    }

    TEST_F(AttackTest, SelfUnknownAndDeadTargetsAreRejected)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        auto now = Clock::now();

        EXPECT_EQ(Attack(*player, player->GetUnitId(), ESkill::Melee, now).error(), EAttackReject::NoTarget);
        EXPECT_EQ(Attack(*player, UnitId{999}, ESkill::Melee, now).error(), EAttackReject::NoTarget);

        // 근거리 20 x 3 = 60 = 몬스터 HP.
        for (int32_t hit = 0; hit < 3; ++hit, now += 600ms)
        {
            ASSERT_TRUE(Attack(*player, monster->GetUnitId(), ESkill::Melee, now));
        }
        EXPECT_TRUE(monster->Combat().IsDead());
        EXPECT_EQ(Attack(*player, monster->GetUnitId(), ESkill::Melee, now).error(), EAttackReject::TargetDead);
        EXPECT_EQ(Attack(*monster, player->GetUnitId(), ESkill::Melee, now).error(), EAttackReject::AttackerDead);
    }

    TEST_F(AttackTest, PacketWithUnknownSkillIsRejectedBeforeAnyRule)
    {
        // 클라이언트가 보내는 것과 같은 바이트를 같은 디스패처로 넣는다.
        PlayerPacketDispatcher dispatcher;
        PlayerCombat::Register(dispatcher);
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);

        const auto send = [&](const uint8_t skill)
        {
            Core::BinaryWriter writer;
            writer.Write(monster->GetUnitId());
            writer.Write(skill);
            const auto& payload = writer.GetBuffer();
            dispatcher.Dispatch(PacketId::C2ZAttack, PlayerContext{*player, _zone, PacketId::C2ZAttack, payload}, payload);
        };

        send(7);
        EXPECT_EQ(monster->Combat().GetHp(), kMonsterSpec.maxHp) << "없는 기술";
        send(std::to_underlying(ESkill::Melee));
        EXPECT_EQ(monster->Combat().GetHp(), kMonsterSpec.maxHp - Common::SkillOf(ESkill::Melee)->damage);
    }

    TEST_F(AttackTest, MonsterFindsANearbyPlayerThroughTheGridAndBitesOnItsTick)
    {
        // 두뇌 -> 존 어댑터 -> 격자(대상 찾기) -> ResolveAttack 까지 실제로 잇는다.
        const auto player = AddPlayer(1, 53.0f, 50.0f);
        const auto monster = AddMonster(100, 50.0f, 50.0f);   // 3 떨어짐: 어그로·사거리 안

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});   // 편입 + 격자에 올림(몬스터는 아직 틱을 안 받았다)
        EXPECT_EQ(player->Combat().GetHp(), Common::kPlayerMaxHp);

        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms, &_zone});
        EXPECT_EQ(monster->GetLastActivity(), EMonsterActivity::Attack);
        EXPECT_EQ(monster->GetBrain().GetTarget(), player->GetUnitId());
        EXPECT_EQ(player->Combat().GetHp(), Common::kPlayerMaxHp - kMonsterSpec.bite.damage);

        _zone.Tick(UnitTickContext{0, 0.1f, start + 200ms, &_zone});
        EXPECT_EQ(player->Combat().GetHp(), Common::kPlayerMaxHp - kMonsterSpec.bite.damage) << "쿨다운 중";
        _zone.Tick(UnitTickContext{0, 0.1f, start + 100ms + std::chrono::milliseconds{kMonsterSpec.bite.cooldownMs}, &_zone});
        EXPECT_EQ(player->Combat().GetHp(), Common::kPlayerMaxHp - 2 * kMonsterSpec.bite.damage);
    }

    TEST_F(AttackTest, ZoneTickPutsUnitsOnTheGridAndRevivesDeadPlayers)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 90.0f, 90.0f);   // 멀리 둬서 두뇌가 움직이지 않게

        const auto start = Clock::now();
        _zone.Tick(UnitTickContext{0, 0.1f, start, &_zone});
        EXPECT_TRUE(_zone.Aoi()->Contains(player->GetUnitId())) << "편입된 틱에 격자에도 올라간다";
        EXPECT_TRUE(_zone.Aoi()->Contains(monster->GetUnitId()));

        (void)player->Combat().TakeDamage(Common::kPlayerMaxHp, start);
        _zone.Tick(UnitTickContext{0, 0.1f, start + 2s, &_zone});
        EXPECT_TRUE(player->Combat().IsDead());
        _zone.Tick(UnitTickContext{0, 0.1f, start + std::chrono::milliseconds{Common::kPlayerRespawnMs}, &_zone});
        EXPECT_EQ(player->Combat().GetHp(), Common::kPlayerMaxHp) << "제자리에서 다시 일어난다";

        ASSERT_TRUE(_zone.Units().RemoveUnit(player->GetUnitId()));
        _zone.Tick(UnitTickContext{0, 0.1f, start + 4s, &_zone});
        EXPECT_FALSE(_zone.Aoi()->Contains(player->GetUnitId())) << "나간 틱에 격자에서도 빠진다";
    }
}
