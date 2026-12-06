#include <gtest/gtest.h>

#include "TestClasses.h"

#include "Loot/Loot.h"
#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Player/PlayerContext.h"
#include "Unit/CombatComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/ClientPackets.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 파밍(Docs/farming.html): 반사 처치(skills.csv 7, 자기 효과)와 처치 즉시 지급을 존 하나로 본다.
//   반사 처치  켜면 지속 동안 나를 때린 이 존 몬스터가 그 즉시 죽고(처치자 = 나) 그 한 방은 막는다. 끝나면 꺼지고, PvP·경계 너머
//              공격자(옆 존이 보낸 Incoming 타격)에는 적용하지 않는다.
//   즉시 지급  처치자가 이 존 플레이어면 떨어진 룻을 처치자에게 넘길 목록(Zone::TakeKillLoots)에 싣는다. 실제로 넣는 것(BASIC, UoW)은
//              ZoneFlowTest 가 제품 처리기로 본다.
// 레인이 없으므로 통지는 팬아웃 훅으로 받는다.
namespace
{
    using namespace std::chrono_literals;
    using Clock = CombatComponent::Clock;
    using Common::EAttackReject;
    using Common::UnitId;
    using TestSupport::kReflectSkill;

    class FarmingTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::Initialized())
            {
                Core::Ruid::Init(150);
            }
        }

        FarmingTest()
        {
            _zone.SetFanoutObserverForTest([this](const std::vector<Core::SessionId>&, const PacketId packetId, const std::vector<byte>& payload)
            {
                if (packetId == PacketId::Z2CAttackNotify)
                {
                    Common::Z2CAttackNotify notify{};
                    ASSERT_TRUE(Common::FromBytes(notify, payload));
                    _attacks.push_back(notify);
                }
                else if (packetId == PacketId::Z2CSkillNotify)
                {
                    Common::Z2CSkillNotify notify{};
                    ASSERT_TRUE(Common::FromBytes(notify, payload));
                    _skills.push_back(notify);
                }
            });
        }

        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y,
                                                        const ClassSpec& classSpec = TestSupport::CsvClass(Common::ECharacterClass::Knight))
        {
            auto player = std::make_shared<Player>(_worldLink, Core::SessionId{static_cast<uint64_t>(id)}, Common::PlayerId{id},
                                                   Common::ZoneId{1}, x, y,
                                                   std::make_shared<MailModel::RwLocked>(std::vector<Common::MailInfo>{}),
                                                   std::vector<Common::CurrencyInfo>{}, std::vector<Common::ItemInfo>{}, classSpec, TestSupport::TestLevel());
            _zone.Units().AddUnit(player);
            return player;
        }

        [[nodiscard]] std::shared_ptr<Monster> AddMonster(const int64_t id, const float x, const float y,
                                                          const MonsterSpec& spec = kMonsterSpec)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Common::Position{x, y}, spec);
            _zone.Units().AddUnit(monster);
            return monster;
        }

        // 몬스터 기본 공격 1단계 + 같은 시각 2단계.
        void MonsterHits(Monster& monster, const UnitId target, const Clock::time_point now)
        {
            ASSERT_TRUE(_zone.Combat().Request(monster, target, Common::kMonsterAttackSkill, monster.GetSpec().bite, now));
            _zone.Combat().Resolve(now);
        }

        [[nodiscard]] std::expected<void, EAttackReject> UseReflect(Player& player, const Clock::time_point now)
        {
            return _zone.Combat().RequestSkill(player, UnitId{}, TestSupport::CsvSkill(kReflectSkill), now);
        }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
        std::vector<Common::Z2CAttackNotify> _attacks;
        std::vector<Common::Z2CSkillNotify> _skills;
    };

    // 켜면 둘레에 EffectStart(지속 시간)를 알리고 쿨다운을 쓴다. 지속이 끝나면 저절로 꺼진다.
    TEST_F(FarmingTest, ReflectTurnsOnForItsDurationAndUsesTheCooldown)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto now = Clock::now();
        const auto& spec = TestSupport::CsvSkill(kReflectSkill);

        ASSERT_TRUE(UseReflect(*player, now));
        ASSERT_EQ(_skills.size(), 1u);
        EXPECT_EQ(_skills[0].phase, Common::ESkillPhase::EffectStart);
        EXPECT_EQ(_skills[0].durationMs, spec.durationMs);
        EXPECT_EQ(_skills[0].caster, player->GetUnitId());
        EXPECT_FALSE(_skills[0].target.IsValid()) << "대상 없는 기술";

        for (const auto at : {now, now + std::chrono::milliseconds{spec.durationMs - 1}})
        {
            const auto reflect = player->Get<CombatComponent>()->GetReflectView(at);
            ASSERT_TRUE(reflect) << "지속 안에서는 켜져 있다";
            EXPECT_EQ(reflect->skill, kReflectSkill);
        }
        EXPECT_FALSE(player->Get<CombatComponent>()->GetReflectView(now + std::chrono::milliseconds{spec.durationMs}))
            << "지속이 끝나면 꺼진다";

        const auto again = UseReflect(*player, now + 1s);
        ASSERT_FALSE(again);
        EXPECT_EQ(again.error(), EAttackReject::Cooldown);
        EXPECT_TRUE(UseReflect(*player, now + std::chrono::milliseconds{spec.cooldownMs}));
    }

    // 키 4: 직업 기술 목록에 있어야 쓴다(패킷 길). 목록에 없는 직업이면 UnknownSkill.
    TEST_F(FarmingTest, ReflectIsTheFourthClassSkillAndGoesThroughTheAttackPacket)
    {
        PlayerPacketDispatcher dispatcher;
        CombatComponent::RegisterHandlers(dispatcher);
        const auto knight = AddPlayer(1, 10.0f, 10.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto mage = AddPlayer(2, 20.0f, 10.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto legacy = AddPlayer(3, 30.0f, 10.0f, TestSupport::kTestClassSpec);
        ASSERT_EQ(knight->GetClassSpec().Skills()[3].id, kReflectSkill);
        ASSERT_EQ(mage->GetClassSpec().Skills()[3].id, kReflectSkill);

        const auto payload = Common::ToBytes(Common::C2ZAttack{.target = UnitId{}, .skill = kReflectSkill});
        for (const auto& player : {knight, mage, legacy})
        {
            dispatcher.Dispatch(PacketId::C2ZAttack, PlayerContext{*player, _zone, PacketId::C2ZAttack, payload}, payload);
        }
        const auto now = Clock::now();
        EXPECT_TRUE(knight->Get<CombatComponent>()->GetReflectView(now));
        EXPECT_TRUE(mage->Get<CombatComponent>()->GetReflectView(now));
        EXPECT_FALSE(legacy->Get<CombatComponent>()->GetReflectView(now)) << "기술 목록에 없으면 UnknownSkill 로 거절";
    }

    // 켜진 동안 몬스터가 때리면: 그 한 방은 막고(피해 0 통지), 몬스터는 그 즉시 죽고(처치자 = 나, 기술 = 반사), 룻은 나에게 넘길 목록에.
    TEST_F(FarmingTest, MonsterHittingAReflectingPlayerDiesAtOnceAndTheKillerIsThePlayer)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*player, now));
        const auto hpBefore = HpOf(*player);

        ASSERT_NO_FATAL_FAILURE(MonsterHits(*monster, player->GetUnitId(), now));

        EXPECT_EQ(HpOf(*player), hpBefore) << "막은 한 방은 깎지 않는다";
        EXPECT_TRUE(monster->IsDead()) << "때린 몬스터는 그 즉시 죽는다";
        ASSERT_EQ(_attacks.size(), 2u) << "막은 한 방 + 처치";
        EXPECT_EQ(_attacks[0].attacker, monster->GetUnitId());
        EXPECT_EQ(_attacks[0].damage, 0);
        EXPECT_EQ(_attacks[1].attacker, player->GetUnitId()) << "처치자 = 반사를 켠 사람";
        EXPECT_EQ(_attacks[1].target, monster->GetUnitId());
        EXPECT_EQ(_attacks[1].skill, kReflectSkill);
        EXPECT_EQ(_attacks[1].damage, kMonsterSpec.maxHp) << "남은 HP 전부";
        EXPECT_EQ(_attacks[1].targetHp, 0);

        const auto killLoots = _zone.TakeKillLoots();
        ASSERT_EQ(killLoots.size(), 1u);
        EXPECT_EQ(killLoots[0].killer, player->GetPlayerId());
        EXPECT_FALSE(killLoots[0].loots.empty()) << "골드는 늘 떨어진다";
        for (const auto loot : killLoots[0].loots)
        {
            EXPECT_TRUE(_zone.Units().FindUnit(loot)) << "룻은 바닥에 있고 BASIC 이 그것을 줍는다";
        }
        EXPECT_EQ(_zone.Combat().TakeReflectKills(), 1u);
    }

    // 몰이: 여러 마리가 같은 틱에 때려도 전부 죽고 나는 한 대도 맞지 않는다. 몬스터마다 룻 묶음 하나.
    TEST_F(FarmingTest, ManyMonstersHittingInOneTickAllDie)
    {
        const auto player = AddPlayer(1, 50.0f, 50.0f);
        std::vector<std::shared_ptr<Monster>> monsters;
        for (const auto index : std::views::iota(0, 12))
        {
            const float angle = static_cast<float>(index) * 0.5f;
            monsters.push_back(AddMonster(100 + index, 50.0f + 3.0f * std::cos(angle), 50.0f + 3.0f * std::sin(angle)));
        }
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*player, now));
        const auto hpBefore = HpOf(*player);
        for (const auto& monster : monsters)
        {
            ASSERT_TRUE(_zone.Combat().Request(*monster, player->GetUnitId(), Common::kMonsterAttackSkill, monster->GetSpec().bite, now));
        }
        _zone.Combat().Resolve(now);

        EXPECT_EQ(HpOf(*player), hpBefore);
        EXPECT_TRUE(std::ranges::all_of(monsters, [](const auto& monster) { return monster->IsDead(); }));
        EXPECT_EQ(_zone.TakeKillLoots().size(), monsters.size());
    }

    // 보스 광역(범위 기술)도 몬스터의 한 방이라 반사된다.
    TEST_F(FarmingTest, BossAreaSkillIsReflectedToo)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto boss = AddMonster(100, 13.0f, 10.0f, MonsterSpec{.maxHp = 400, .ai = EMonsterAi::Boss});
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*player, now));
        const UnitId targets[] = {player->GetUnitId()};
        const Common::SkillSpec stomp{.range = 8.0f, .cooldownMs = 1000, .damage = 30};   // 보스 광역(반경 8 안에 있다)
        ASSERT_EQ(_zone.Combat().RequestArea(*boss, targets, TestSupport::kRangedSkill, stomp, now), 1);
        _zone.Combat().Resolve(now);
        EXPECT_TRUE(boss->IsDead());
        EXPECT_EQ(HpOf(*player), TestSupport::kTestClassSpec.maxHp);
    }

    // 지속이 끝난 뒤에는 평소처럼 맞고 몬스터는 산다.
    TEST_F(FarmingTest, AfterTheDurationMonsterHitsLandNormally)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto start = Clock::now();
        ASSERT_TRUE(UseReflect(*player, start));
        const auto after = start + std::chrono::milliseconds{TestSupport::CsvSkill(kReflectSkill).durationMs};

        ASSERT_NO_FATAL_FAILURE(MonsterHits(*monster, player->GetUnitId(), after));
        EXPECT_EQ(HpOf(*player), TestSupport::kTestClassSpec.maxHp - kMonsterSpec.bite.damage);
        EXPECT_FALSE(monster->IsDead());
        EXPECT_TRUE(_zone.TakeKillLoots().empty());
    }

    // PvP: 플레이어가 반사를 켠 플레이어를 때리면 평소대로 깎이고 때린 사람은 멀쩡하다(몬스터만 반사).
    TEST_F(FarmingTest, PlayerHitsAreNotReflected)
    {
        const auto target = AddPlayer(1, 10.0f, 10.0f);
        const auto attacker = AddPlayer(2, 12.0f, 10.0f);
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*target, now));

        const auto& slash = TestSupport::CsvSkill(TestSupport::kMeleeSkill);
        ASSERT_TRUE(_zone.Combat().Request(*attacker, target->GetUnitId(), slash.id, slash, now));
        _zone.Combat().Resolve(now);
        EXPECT_EQ(HpOf(*target), TestSupport::kTestClassSpec.maxHp - slash.damage);
        EXPECT_FALSE(attacker->IsDead());
        EXPECT_EQ(_zone.Combat().TakeReflectKills(), 0u);
    }

    // 경계 너머 공격자(옆 존이 판정해 보낸 Incoming 타격): 공격자가 다른 존 프로세스에 있어 여기서 죽일 수 없다 -- 평소대로 깎는다.
    // (지금 몬스터는 경계 너머를 때리지 않아 실제로는 PvP 만 이 길로 온다.)
    TEST_F(FarmingTest, HitsFromBeyondTheBoundaryAreNotReflected)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*player, now));

        _zone.Combat().EnqueueIncoming(Common::GhostHit{.attacker = UnitId{777}, .target = player->GetUnitId(), .targetZone = Common::ZoneId{1},
                                                        .skill = Common::kMonsterAttackSkill, .damage = 8});
        _zone.Combat().Resolve(now);
        EXPECT_EQ(HpOf(*player), TestSupport::kTestClassSpec.maxHp - 8);
        EXPECT_EQ(_zone.Combat().TakeReflectKills(), 0u);
        EXPECT_TRUE(_zone.TakeKillLoots().empty());
    }

    // 평소 처치도 처치자가 이 존 플레이어면 즉시 지급 목록에 오른다(기본 all).
    TEST_F(FarmingTest, NormalKillByAPlayerOffersTheLootToTheKiller)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const auto now = Clock::now();
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kMonsterSpec.maxHp - 1, now);
        const auto& slash = TestSupport::CsvSkill(TestSupport::kMeleeSkill);
        ASSERT_TRUE(_zone.Combat().Request(*player, monster->GetUnitId(), slash.id, slash, now));
        _zone.Combat().Resolve(now);
        ASSERT_TRUE(monster->IsDead());

        const auto killLoots = _zone.TakeKillLoots();
        ASSERT_EQ(killLoots.size(), 1u);
        EXPECT_EQ(killLoots[0].killer, player->GetPlayerId());
        EXPECT_TRUE(_zone.TakeKillLoots().empty()) << "걷으면 통이 빈다";
    }

    // 리뷰 R1·C1-01: 같은 Resolve 에서 치명적 PvP 적중이 먼저 들어가 반사 중인 사람이 쓰러지면, 뒤의 몬스터 적중은 죽은 대상 적중이라 버린다
    // -- 죽은 사람이 몬스터를 반사 처치하지 않고, HP 0 대상에 피해 0 통지도 즉시 지급 제안도 없다.
    TEST_F(FarmingTest, DeadReflectingPlayerDoesNotReflectALaterMonsterHitInTheSameResolve)
    {
        const auto target = AddPlayer(1, 10.0f, 10.0f);
        const auto attacker = AddPlayer(2, 12.0f, 10.0f);
        const auto monster = AddMonster(100, 10.0f, 12.0f);
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*target, now));
        const auto& slash = TestSupport::CsvSkill(TestSupport::kMeleeSkill);
        (void)target->Get<CombatComponent>().WLock()->TakeDamage(TestSupport::kTestClassSpec.maxHp - slash.damage, now);   // 한 방이면 쓰러진다
        _skills.clear();

        ASSERT_TRUE(_zone.Combat().Request(*attacker, target->GetUnitId(), slash.id, slash, now));                                   // 먼저: 치명적 PvP
        ASSERT_TRUE(_zone.Combat().Request(*monster, target->GetUnitId(), Common::kMonsterAttackSkill, monster->GetSpec().bite, now));   // 다음: 몬스터
        _zone.Combat().Resolve(now);

        EXPECT_TRUE(target->IsDead());
        EXPECT_FALSE(monster->IsDead()) << "죽은 사람은 반사하지 않는다";
        EXPECT_EQ(_zone.Combat().TakeReflectKills(), 0u);
        EXPECT_TRUE(_zone.TakeKillLoots().empty()) << "반사 처치 제안이 없다";
        ASSERT_EQ(_attacks.size(), 1u) << "PvP 처치 한 통만(죽은 대상에 피해 0 통지 없음)";
        EXPECT_EQ(_attacks[0].attacker, attacker->GetUnitId());
        EXPECT_EQ(_attacks[0].targetHp, 0);
    }

    // 리뷰 C1-03: 자기 효과 켜기는 생존 확인과 켜기가 한 잠금이다(묶음 함수). 쓰러진 칸에서는 AttackerDead 로 거절하고 효과도 쿨다운도 쓰지 않는다
    // -- RequestSkill 의 IsDead() 와 TryBeginSelfEffect 사이에 쓰러져도 죽은 채 반사가 켜지지 않는다.
    TEST_F(FarmingTest, SelfEffectIsRefusedOnADeadCombatSlotWithoutUsingTheCooldown)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto now = Clock::now();
        const auto& spec = TestSupport::CsvSkill(kReflectSkill);
        (void)player->Get<CombatComponent>().WLock()->TakeDamage(100'000, now);
        ASSERT_TRUE(player->IsDead());

        const auto begun = player->Get<CombatComponent>().WLock()->TryBeginSelfEffect(spec, now);
        ASSERT_FALSE(begun) << "쓰러진 채 켜지면 안 된다";
        EXPECT_EQ(begun.error(), EAttackReject::AttackerDead);
        EXPECT_FALSE(player->Get<CombatComponent>()->GetReflectView(now));
        EXPECT_TRUE(player->Get<CombatComponent>()->IsSkillReady(kReflectSkill, now)) << "쿨다운을 쓰지 않는다";
    }

    // 2차 리뷰 C1-06: 반사를 묻는 길은 GetReflectView 하나다. 켜진 채 쓰러지면 지속 시간이 남아도 반사하지 않는다(생존과 효과를 한 잠금에서).
    TEST_F(FarmingTest, ReflectViewIsEmptyOnceDownEvenWhileTheEffectLasts)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto now = Clock::now();
        ASSERT_TRUE(UseReflect(*player, now));
        ASSERT_TRUE(player->Get<CombatComponent>()->GetReflectView(now));

        (void)player->Get<CombatComponent>().WLock()->TakeDamage(100'000, now);
        ASSERT_TRUE(player->IsDead());
        EXPECT_FALSE(player->Get<CombatComponent>()->GetReflectView(now)) << "쓰러지면 반사 없음";
    }

    // 넘기지 않는 경우(룻은 바닥에 그대로): 설정 끔, 반사만인데 평소 처치, 처치자가 플레이어가 아님(몬스터·떠난 사람), 옆 존 타격.
    TEST_F(FarmingTest, KillLootIsOfferedOnlyToALocalPlayerKillerAndFollowsTheSetting)
    {
        const auto player = AddPlayer(1, 10.0f, 10.0f);
        const auto monster = AddMonster(100, 12.0f, 10.0f);
        const UnitId loot{Core::Ruid::Create()};
        const auto offer = [&](const UnitId killer, const PendingHit::ERoute route, const bool byReflect)
        {
            _zone.OfferKillLoot(killer, route, byReflect, std::vector<UnitId>{loot});
            return _zone.TakeKillLoots().size();
        };

        EXPECT_EQ(_zone.GetKillLootGrant(), EKillLootGrant::All) << "기본은 켬";
        EXPECT_EQ(offer(player->GetUnitId(), PendingHit::ERoute::Local, false), 1u);
        EXPECT_EQ(offer(monster->GetUnitId(), PendingHit::ERoute::Local, false), 0u) << "처치자가 몬스터";
        EXPECT_EQ(offer(UnitId{4242}, PendingHit::ERoute::Local, false), 0u) << "처치자가 이 존에 없다";
        EXPECT_EQ(offer(player->GetUnitId(), PendingHit::ERoute::Incoming, false), 0u) << "경계 너머 처치자";
        _zone.OfferKillLoot(player->GetUnitId(), PendingHit::ERoute::Local, false, {});
        EXPECT_TRUE(_zone.TakeKillLoots().empty()) << "떨어진 것이 없으면 넘길 것도 없다";

        _zone.SetKillLootGrant(EKillLootGrant::Reflect);
        EXPECT_EQ(offer(player->GetUnitId(), PendingHit::ERoute::Local, false), 0u) << "반사만: 평소 처치는 바닥";
        EXPECT_EQ(offer(player->GetUnitId(), PendingHit::ERoute::Local, true), 1u);

        _zone.SetKillLootGrant(EKillLootGrant::Off);
        EXPECT_EQ(offer(player->GetUnitId(), PendingHit::ERoute::Local, true), 0u) << "끔: 늘 바닥";
    }
}
