#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"

#include <map>

#include "Data/GameData.h"
#include "Data/SkillTable.h"
#include "Monster/Monster.h"
#include "Player/LevelModel.h"
#include "Player/Player.h"
#include "Player/PlayerLevel.h"
#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Base/CsvFile.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 경계 너머 전투(Docs/zone-boundary-combat.html). 존 둘(왼쪽 1 = x 0~100, 오른쪽 2 = x 100~200, y 0~100)을 띄우고 World 대신
// 고스트 조각을 이어 준다. 한 걸음(Step) = 두 존이 한 틱씩 돌고 그 틱 조각을 FilterGhostSyncFor 로 골라 옆 존에 넣는다(받는 존은 다음 틱에 반영).
namespace
{
    using TestSupport::kTestClassSpec;

    using Common::UnitId;

    constexpr Common::ZoneId kLeft{1};
    constexpr Common::ZoneId kRight{2};
    constexpr Common::ZoneRect kLeftRect{0.0f, 100.0f, 0.0f, 100.0f};
    constexpr Common::ZoneRect kRightRect{100.0f, 200.0f, 0.0f, 100.0f};
    constexpr int64_t kMonster = 9001;

    const Common::SkillSpec kMelee = kTestClassSpec.BasicAttack();

    // 서 있기만 하는 몬스터(테스트 몹). 곁의 사람을 쫓아가 때리면 위치·통지가 섞이므로 과녁은 이것으로 세운다.
    [[nodiscard]] MonsterSpec DummySpec()
    {
        MonsterSpec spec = kMonsterSpec;
        spec.ai = EMonsterAi::Dummy;
        return spec;
    }

    class BoundaryCombatTest : public ::testing::Test
    {
    protected:
        // 몬스터가 쓰러지면 룻이 떨어지고 룻 id 는 RUID 로 발급한다(이 묶음만 따로 돌려도 되게).
        static void SetUpTestSuite()
        {
            if (!Core::Ruid::IsInitialized())
            {
                Core::Ruid::Init(150);
            }
        }

        BoundaryCombatTest()
            : _left(ZoneDef{kLeft, kLeftRect.xMin, kLeftRect.xMax, kLeftRect.yMin, kLeftRect.yMax}, _leftLink)
            , _right(ZoneDef{kRight, kRightRect.xMin, kRightRect.xMax, kRightRect.yMin, kRightRect.yMax}, _rightLink)
        {
            for (auto* const zone : {&_left, &_right})
            {
                zone->SetGhostEnabled(true);
                zone->SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets,
                                                      const PacketId packetId, const std::vector<byte>& payloadBytes)
                {
                    if (packetId == PacketId::Z2CSkillNotify)
                    {
                        Common::Z2CSkillNotify skill{};
                        ASSERT_TRUE(Common::TryFromBytes(skill, payloadBytes));
                        for (const auto target : targets)
                        {
                            _skills[target].push_back(skill);
                        }
                        return;
                    }
                    if (packetId == PacketId::Z2CLevelUpNotify)
                    {
                        Common::Z2CLevelUpNotify levelUp{};
                        ASSERT_TRUE(Common::TryFromBytes(levelUp, payloadBytes));
                        for (const auto target : targets)
                        {
                            _levelUps[target].push_back(levelUp);
                        }
                        return;
                    }
                    if (packetId != PacketId::Z2CAttackNotify)
                    {
                        return;
                    }
                    Common::Z2CAttackNotify notify{};
                    ASSERT_TRUE(Common::TryFromBytes(notify, payloadBytes));
                    for (const auto target : targets)
                    {
                        _attacks[target].push_back(notify);
                    }
                });
            }
            _left.SetGhostSyncObserverForTest([this](std::vector<Common::Z2WGhostSync>&& chunks)
            {
                _leftSyncs.append_range(chunks);
            });
            _right.SetGhostSyncObserverForTest([this](std::vector<Common::Z2WGhostSync>&& chunks)
            {
                _rightSyncs.append_range(chunks);
            });
        }

        [[nodiscard]] Player::SPtr AddPlayer(Zone& zone, const int64_t id, const float x, const float y,
                                                        const ClassSpec& classSpec = kTestClassSpec)
        {
            auto player = TestSupport::MakePlayer(zone.GetWorldLink(), Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, zone.GetZoneId(), x, y, classSpec);
            (void)zone.Units().TryAddUnit(player);
            return player;
        }

        [[nodiscard]] static Monster::SPtr AddMonster(Zone& zone, const int64_t id, const float x, const float y,
                                                                 const MonsterSpec& spec = kMonsterSpec)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, zone.GetZoneId(), Common::Position{x, y}, spec);
            (void)zone.Units().TryAddUnit(monster);
            return monster;
        }

        void Step()
        {
            _now += std::chrono::milliseconds{50};
            _left.Tick(UnitTickContext{0, 0.05f, _now, &_left});
            _right.Tick(UnitTickContext{0, 0.05f, _now, &_right});
            for (auto& chunk : std::exchange(_leftSyncs, {}))
            {
                if (_tamperFromLeft)
                {
                    _tamperFromLeft(chunk);
                }
                _right.ReceiveGhostSync(Common::FilterGhostSyncFor(chunk, kRightRect, kRight));
            }
            for (const auto& chunk : std::exchange(_rightSyncs, {}))
            {
                _left.ReceiveGhostSync(Common::FilterGhostSyncFor(chunk, kLeftRect, kLeft));
            }
        }

        [[nodiscard]] const std::vector<Common::Z2CAttackNotify>& AttacksSeenBy(const Player::SPtr& player)
        {
            return _attacks[player->GetClientSessionId()];
        }

        [[nodiscard]] const std::vector<Common::Z2CSkillNotify>& SkillsSeenBy(const Player::SPtr& player)
        {
            return _skills[player->GetClientSessionId()];
        }

        [[nodiscard]] const std::vector<Common::Z2CLevelUpNotify>& LevelUpsSeenBy(const Player::SPtr& player)
        {
            return _levelUps[player->GetClientSessionId()];
        }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }

        Core::SessionHolder _leftLink;
        Core::SessionHolder _rightLink;
        Zone _left;
        Zone _right;
        std::chrono::steady_clock::time_point _now{std::chrono::steady_clock::now()};
        std::vector<Common::Z2WGhostSync> _leftSyncs;
        std::vector<Common::Z2WGhostSync> _rightSyncs;
        std::map<Core::SessionId, std::vector<Common::Z2CAttackNotify>> _attacks;
        std::map<Core::SessionId, std::vector<Common::Z2CSkillNotify>> _skills;
        std::map<Core::SessionId, std::vector<Common::Z2CLevelUpNotify>> _levelUps;
        // 왼쪽 존 조각을 오른쪽에 넘기기 전에 고친다(링크가 깨진 바이트를 보낸 척)
        std::function<void(Common::Z2WGhostSync&)> _tamperFromLeft;
    };

    // 판정 뒤 세 걸음: 오른쪽 틱(조각에 실음) -> 왼쪽 틱(깎고 통지를 조각에) -> 오른쪽 틱(때린 사람에게).
    TEST_F(BoundaryCombatTest, PlayerHitsAMonsterAcrossTheBoundaryAndSeesTheResult)
    {
        const auto monster = AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto watcher = AddPlayer(_left, 1, 90.0f, 50.0f);
        // 경계 너머, 몬스터와 6 떨어짐(근거리 5 + 여유 3 안)
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "몬스터가 오른쪽 존에 고스트로 들어왔다";
        EXPECT_EQ(_right.Units().FindUnit(UnitId{kMonster}), nullptr);

        const auto request = _right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee,
                                                     _now);
        ASSERT_TRUE(request.has_value()) << "고스트도 판정을 통과한다(전엔 대상 없음)";
        EXPECT_EQ(request->route, PendingHit::ERoute::Outgoing);

        Step();
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 1u) << "오른쪽 존은 깎지 않고 조각에 실어 보냈다";
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp) << "아직 왼쪽 존이 받기 전";

        Step();
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - kMelee.damage) << "원래 존(왼쪽)이 깎는다";
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 1u);
        ASSERT_EQ(AttacksSeenBy(watcher).size(), 1u) << "왼쪽 존 사람은 바로 본다";
        EXPECT_EQ(AttacksSeenBy(watcher).front().attacker, attacker->GetUnitId());
        EXPECT_EQ(AttacksSeenBy(watcher).front().zoneId, kLeft) << "판정한 존(대상 존)의 번호";
        EXPECT_TRUE(AttacksSeenBy(attacker).empty()) << "때린 사람에게는 고스트 통지로 한 걸음 뒤에 간다";

        Step();
        ASSERT_EQ(AttacksSeenBy(attacker).size(), 1u);
        const auto& seen = AttacksSeenBy(attacker).front();
        EXPECT_EQ(seen.target, UnitId{kMonster});
        EXPECT_EQ(seen.damage, kMelee.damage);
        EXPECT_EQ(seen.targetHp, kMonsterSpec.maxHp - kMelee.damage);
        EXPECT_FLOAT_EQ(seen.attackerAt.x, 103.0f) << "서버가 판정에 쓴 공격자 위치";
        EXPECT_FLOAT_EQ(seen.targetAt.x, 97.0f) << "서버가 판정에 쓴 대상(고스트) 위치";
        EXPECT_EQ(seen.zoneId, kLeft) << "고스트 이벤트로 돌아와도 판정한 존 번호 그대로다(공격자 존 번호로 바뀌지 않는다)";
    }

    // 고스트 대상은 사거리에 kGhostRangeSlack 을 더한다(플레이어 공격이라 kClientLagSlack 도).
    TEST_F(BoundaryCombatTest, GhostTargetsGetTheRangeSlackAndNothingMore)
    {
        (void)AddMonster(_left, kMonster, 95.0f, 50.0f);
        const auto inside = AddPlayer(
            _right, 2, 95.0f + kMelee.range + Common::kGhostRangeSlack + Common::kClientLagSlack - 0.1f, 50.0f);
        const auto outside = AddPlayer(
            _right, 3, 95.0f + kMelee.range + Common::kGhostRangeSlack + Common::kClientLagSlack + 0.1f, 50.0f);
        Step();
        Step();

        const auto tooFar = _right.Combat().Request(*outside, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now);
        ASSERT_FALSE(tooFar.has_value());
        EXPECT_EQ(tooFar.error(), Common::EAttackReject::OutOfRange);

        EXPECT_TRUE(
            _right.Combat().Request(*inside, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        const auto again = _right.Combat().Request(*inside, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now);
        ASSERT_FALSE(again.has_value());
        EXPECT_EQ(again.error(), Common::EAttackReject::Cooldown) << "쿨다운은 공격자 존이 본다(결정 ①)";
    }

    // 고스트의 생존은 마지막 조각의 HP 로 본다.
    TEST_F(BoundaryCombatTest, DeadOrUnknownGhostIsRejected)
    {
        const auto monster = AddMonster(_left, kMonster, 97.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kMonsterSpec.maxHp, _now);
        Step();
        Step();

        const auto dead = _right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now);
        ASSERT_FALSE(dead.has_value());
        EXPECT_EQ(dead.error(), Common::EAttackReject::TargetDead);

        const auto unknown = _right.Combat().Request(*attacker, UnitId{4242}, TestSupport::kMeleeSkill, kMelee, _now);
        ASSERT_FALSE(unknown.has_value());
        EXPECT_EQ(unknown.error(), Common::EAttackReject::NoTarget);
    }

    // 존 이동 중인 대상은 깎지 않는다(결정 ③).
    TEST_F(BoundaryCombatTest, IncomingHitForACrossingTargetIsDroppedAtTheTarget)
    {
        const auto target = AddPlayer(_left, 1, 97.0f, 50.0f);
        ASSERT_TRUE(target->TryBeginZoneCrossing());
        _left.ReceiveGhostSync(Common::W2ZGhostSync{
            .zoneId = kRight,
            .channel = Common::kFirstChannel,
            .tickSeq = 1,
            .last = true,
            .hits = {Common::GhostHit{.attacker = UnitId{2}, .target = target->GetUnitId(), .targetZone = kLeft,
                                      .skill = TestSupport::kMeleeSkill, .damage = kMelee.damage}},
        });
        Step();
        EXPECT_EQ(HpOf(*target), kTestClassSpec.maxHp);
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 0u);
        EXPECT_EQ(_left.Combat().GetIncomingStats().dropped, 1u);
    }

    // 원격 공격자는 대상 존에 없어 "공격자가 이미 죽었나"를 건너뛴다(결정 ④).
    TEST_F(BoundaryCombatTest, BothSidesCanKillEachOtherInTheSameExchange)
    {
        const auto left = AddPlayer(_left, 1, 97.0f, 50.0f);
        const auto right = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(left->GetUnitId()));
        ASSERT_TRUE(_left.IsGhost(right->GetUnitId()));

        (void)left->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp - 1, _now);
        (void)right->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp - 1, _now);
        // 고스트 HP 를 맞춘다(판정이 옛 HP 로 보지 않게)
        Step();

        ASSERT_TRUE(
            _left.Combat().Request(*left, right->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        ASSERT_TRUE(
            _right.Combat().Request(*right, left->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();
        Step();
        EXPECT_TRUE(left->IsDead());
        EXPECT_TRUE(right->IsDead()) << "먼저 친 쪽을 가리지 않는다 -- 둘 다 쓰러진다";
    }

    TEST_F(BoundaryCombatTest, AreaSkillHitsGhostsThroughTheOutgoingPath)
    {
        // 부채꼴 120도, 반지름 7, 시전 300ms
        const auto& cleave = TestSupport::CsvSkill(Common::SkillId{2});
        const auto first = AddMonster(_left, kMonster, 98.0f, 50.0f, DummySpec());
        const auto second = AddMonster(_left, kMonster + 1, 97.0f, 52.0f, DummySpec());
        // 13: 부채꼴 밖
        const auto behind = AddMonster(_left, kMonster + 2, 90.0f, 50.0f, DummySpec());
        const auto knight = AddPlayer(_right, 2, 103.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster + 1}));

        ASSERT_TRUE(_right.Combat().RequestSkill(*knight, UnitId{kMonster}, cleave, _now));
        for (int32_t step = 0; step < 10; ++step)
        {
            Step();
        }
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 2u) << "고스트 둘을 원래 존으로 보냈다";
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 2u);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - cleave.damage);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp - cleave.damage);
        EXPECT_EQ(HpOf(*behind), kMonsterSpec.maxHp);
        EXPECT_FALSE(AttacksSeenBy(knight).empty()) << "결과는 고스트 통지로 돌아온다";
    }

    // World 는 타격을 위치가 아니라 대상의 원래 존 번호로 고른다: 띠가 겹치는 다른 이웃에는 가지 않는다.
    TEST(GhostHitFilterTest, HitsGoOnlyToTheTargetsOwnZone)
    {
        Common::Z2WGhostSync sync{.zoneId = kRight, .channel = Common::kFirstChannel, .tickSeq = 3, .last = true};
        sync.hits = {Common::GhostHit{.attacker = UnitId{1}, .target = UnitId{2}, .targetZone = kLeft},
                     Common::GhostHit{.attacker = UnitId{1}, .target = UnitId{3}, .targetZone = Common::ZoneId{4}}};

        const auto left = Common::FilterGhostSyncFor(sync, kLeftRect, kLeft);
        ASSERT_EQ(left.hits.size(), 1u);
        EXPECT_EQ(left.hits.front().target, UnitId{2});

        const auto other = Common::FilterGhostSyncFor(sync, Common::ZoneRect{100.0f, 200.0f, 100.0f, 200.0f},
                                                      Common::ZoneId{3});
        EXPECT_TRUE(other.hits.empty());
    }

}
