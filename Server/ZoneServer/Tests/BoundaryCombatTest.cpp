#include <gtest/gtest.h>

#include <map>

#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Unit/CombatComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 경계 너머 전투(Docs/zone-boundary-combat.html). 존 둘을 띄우고 World 대신 고스트 조각을 서로 이어 준다:
// 왼쪽 존 1 은 x 0~100, 오른쪽 존 2 는 x 100~200 (y 는 둘 다 0~100). 한 걸음(Step) = 두 존이 한 틱씩 돌고 그 틱의 조각을
// World 처럼 골라(FilterGhostSyncFor) 옆 존에 넣는다.
namespace
{
    using Common::UnitId;

    constexpr Common::ZoneId kLeft{1};
    constexpr Common::ZoneId kRight{2};
    constexpr Common::ZoneRect kLeftRect{0.0f, 100.0f, 0.0f, 100.0f};
    constexpr Common::ZoneRect kRightRect{100.0f, 200.0f, 0.0f, 100.0f};
    constexpr int64_t kMonster = 9001;

    const Common::SkillSpec kMelee = *Common::SkillOf(Common::ESkill::Melee);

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
        BoundaryCombatTest()
            : _left(ZoneDef{kLeft, kLeftRect.xMin, kLeftRect.xMax, kLeftRect.yMin, kLeftRect.yMax}, _leftLink)
            , _right(ZoneDef{kRight, kRightRect.xMin, kRightRect.xMax, kRightRect.yMin, kRightRect.yMax}, _rightLink)
        {
            for (auto* const zone : {&_left, &_right})
            {
                zone->SetGhostEnabled(true);
                zone->SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                      const std::vector<byte>& payload)
                {
                    if (packetId != PacketId::Z2CAttackNotify)
                    {
                        return;
                    }
                    Common::Z2CAttackNotify notify{};
                    ASSERT_TRUE(Common::FromBytes(notify, payload));
                    for (const auto target : targets)
                    {
                        _attacks[target].push_back(notify);
                    }
                });
            }
            _left.SetGhostSyncObserverForTest([this](std::vector<Common::Z2WGhostSync>&& chunks) { _fromLeft.append_range(chunks); });
            _right.SetGhostSyncObserverForTest([this](std::vector<Common::Z2WGhostSync>&& chunks) { _fromRight.append_range(chunks); });
        }

        [[nodiscard]] std::shared_ptr<Player> AddPlayer(Zone& zone, const int64_t id, const float x, const float y)
        {
            auto player = std::make_shared<Player>(zone.GetWorldLink(), Core::SessionId{static_cast<uint64_t>(id)},
                                                   Common::PlayerId{id}, zone.GetZoneId(), x, y,
                                                   std::make_shared<MailModel::RwLocked>(std::vector<Common::MailInfo>{}),
                                                   std::vector<Common::CurrencyInfo>{}, std::vector<Common::ItemInfo>{});
            zone.Units().AddUnit(player);
            return player;
        }

        [[nodiscard]] static std::shared_ptr<Monster> AddMonster(Zone& zone, const int64_t id, const float x, const float y,
                                                                 const MonsterSpec& spec = kMonsterSpec)
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, zone.GetZoneId(), Common::Position{x, y}, spec);
            zone.Units().AddUnit(monster);
            return monster;
        }

        // 두 존이 한 틱씩 돌고, 그 틱 조각을 World 처럼 받을 존 몫만 골라 넘긴다(받는 존은 다음 틱에 반영한다).
        void Step()
        {
            _now += std::chrono::milliseconds{50};
            _left.Tick(UnitTickContext{0, 0.05f, _now, &_left});
            _right.Tick(UnitTickContext{0, 0.05f, _now, &_right});
            for (const auto& chunk : std::exchange(_fromLeft, {}))
            {
                _right.ReceiveGhostSync(Common::FilterGhostSyncFor(chunk, kRightRect, kRight));
            }
            for (const auto& chunk : std::exchange(_fromRight, {}))
            {
                _left.ReceiveGhostSync(Common::FilterGhostSyncFor(chunk, kLeftRect, kLeft));
            }
        }

        [[nodiscard]] const std::vector<Common::Z2CAttackNotify>& AttacksSeenBy(const std::shared_ptr<Player>& player)
        {
            return _attacks[player->GetClientSessionId()];
        }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }

        Core::SessionHolder _leftLink;
        Core::SessionHolder _rightLink;
        Zone _left;
        Zone _right;
        std::chrono::steady_clock::time_point _now{std::chrono::steady_clock::now()};
        std::vector<Common::Z2WGhostSync> _fromLeft;
        std::vector<Common::Z2WGhostSync> _fromRight;
        std::map<Core::SessionId, std::vector<Common::Z2CAttackNotify>> _attacks;
    };

    // 오른쪽 존 사람이 경계 너머 왼쪽 존 몬스터를 때린다. 왼쪽 존이 깎고, 결과가 고스트 통지로 돌아와 때린 사람에게 보인다.
    // 판정 -> 오른쪽 틱(조각에 실음) -> 왼쪽 틱(깎고 알림, 통지를 조각에) -> 오른쪽 틱(때린 사람에게) = 세 걸음.
    TEST_F(BoundaryCombatTest, PlayerHitsAMonsterAcrossTheBoundaryAndSeesTheResult)
    {
        const auto monster = AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto watcher = AddPlayer(_left, 1, 90.0f, 50.0f);      // 왼쪽 존에서 몬스터 곁에 선 사람
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);   // 경계 너머, 몬스터와 6 떨어짐(근거리 5 + 여유 3 안)
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "몬스터가 오른쪽 존에 고스트로 들어왔다";
        EXPECT_EQ(_right.Units().FindUnit(UnitId{kMonster}), nullptr);

        const auto request = _right.Combat().Request(*attacker, UnitId{kMonster}, Common::ESkill::Melee, kMelee, _now);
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
        EXPECT_TRUE(AttacksSeenBy(attacker).empty()) << "때린 사람에게는 고스트 통지로 한 걸음 뒤에 간다";

        Step();
        ASSERT_EQ(AttacksSeenBy(attacker).size(), 1u);
        const auto& seen = AttacksSeenBy(attacker).front();
        EXPECT_EQ(seen.target, UnitId{kMonster});
        EXPECT_EQ(seen.damage, kMelee.damage);
        EXPECT_EQ(seen.targetHp, kMonsterSpec.maxHp - kMelee.damage);
        EXPECT_FLOAT_EQ(seen.attackerAt.x, 103.0f) << "서버가 판정에 쓴 공격자 위치";
        EXPECT_FLOAT_EQ(seen.targetAt.x, 97.0f) << "서버가 판정에 쓴 대상(고스트) 위치";
    }

    // 고스트 대상은 사거리에 여유(kGhostRangeSlack)를 더한다. 여유 밖은 거절하고, 거절은 쿨다운을 쓰지 않는다.
    TEST_F(BoundaryCombatTest, GhostTargetsGetTheRangeSlackAndNothingMore)
    {
        (void)AddMonster(_left, kMonster, 95.0f, 50.0f);
        const auto inside = AddPlayer(_right, 2, 95.0f + kMelee.range + Common::kGhostRangeSlack - 0.1f, 50.0f);
        const auto outside = AddPlayer(_right, 3, 95.0f + kMelee.range + Common::kGhostRangeSlack + 0.1f, 50.0f);
        Step();
        Step();

        const auto tooFar = _right.Combat().Request(*outside, UnitId{kMonster}, Common::ESkill::Melee, kMelee, _now);
        ASSERT_FALSE(tooFar.has_value());
        EXPECT_EQ(tooFar.error(), Common::EAttackReject::OutOfRange);

        EXPECT_TRUE(_right.Combat().Request(*inside, UnitId{kMonster}, Common::ESkill::Melee, kMelee, _now).has_value());
        const auto again = _right.Combat().Request(*inside, UnitId{kMonster}, Common::ESkill::Melee, kMelee, _now);
        ASSERT_FALSE(again.has_value());
        EXPECT_EQ(again.error(), Common::EAttackReject::Cooldown) << "쿨다운은 공격자 존이 본다(결정 ①)";
    }

    // 쓰러진 고스트는 때릴 수 없다(마지막 조각의 HP). 고스트도 진짜도 아닌 id 는 대상 없음.
    TEST_F(BoundaryCombatTest, DeadOrUnknownGhostIsRejected)
    {
        const auto monster = AddMonster(_left, kMonster, 97.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(kMonsterSpec.maxHp, _now);
        Step();
        Step();

        const auto dead = _right.Combat().Request(*attacker, UnitId{kMonster}, Common::ESkill::Melee, kMelee, _now);
        ASSERT_FALSE(dead.has_value());
        EXPECT_EQ(dead.error(), Common::EAttackReject::TargetDead);

        const auto unknown = _right.Combat().Request(*attacker, UnitId{4242}, Common::ESkill::Melee, kMelee, _now);
        ASSERT_FALSE(unknown.has_value());
        EXPECT_EQ(unknown.error(), Common::EAttackReject::NoTarget);
    }

    // 판정과 실어 보내기 사이에 고스트가 사라지면(대상이 띠를 떠남·존을 옮김) 버리고 센다(결정 ③).
    TEST_F(BoundaryCombatTest, HitOnAGhostThatVanishedIsDroppedAtTheSource)
    {
        (void)AddMonster(_left, kMonster, 97.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_left.Units().RemoveUnit(UnitId{kMonster}));
        Step();   // 왼쪽 조각에서 빠졌다. 오른쪽 존은 다음 틱에 고스트를 지운다
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "아직은 남아 있어 판정은 통과한다";
        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, Common::ESkill::Melee, kMelee, _now).has_value());

        Step();
        EXPECT_FALSE(_right.IsGhost(UnitId{kMonster}));
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 0u);
        EXPECT_EQ(_right.GetOutgoingHitStats().dropped, 1u);
    }

    // 받은 타격의 대상이 이 존에 없으면 버리고 센다(새 주인 존으로 넘겨주지 않는다, 결정 ③).
    TEST_F(BoundaryCombatTest, IncomingHitForAMissingTargetIsDroppedAtTheTarget)
    {
        _left.ReceiveGhostSync(Common::W2ZGhostSync{
            .zoneId = kRight,
            .channel = Common::kFirstChannel,
            .tickSeq = 1,
            .last = true,
            .hits = {Common::GhostHit{.attacker = UnitId{2}, .target = UnitId{4242}, .targetZone = kLeft,
                                      .skill = Common::ESkill::Melee, .damage = 20}},
        });
        Step();
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 0u);
        EXPECT_EQ(_left.Combat().GetIncomingStats().dropped, 1u);
    }

    // 경계에서는 서로 동시에 죽을 수 있다(결정 ④): 원격 공격자는 대상 존에 없어 "공격자가 이미 죽었나"를 건너뛴다.
    TEST_F(BoundaryCombatTest, BothSidesCanKillEachOtherInTheSameExchange)
    {
        const auto left = AddPlayer(_left, 1, 97.0f, 50.0f);
        const auto right = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(left->GetUnitId()));
        ASSERT_TRUE(_left.IsGhost(right->GetUnitId()));

        // 둘 다 한 대면 쓰러지게 남겨 둔다.
        (void)left->Get<CombatComponent>().WLock()->TakeDamage(Common::kPlayerMaxHp - 1, _now);
        (void)right->Get<CombatComponent>().WLock()->TakeDamage(Common::kPlayerMaxHp - 1, _now);
        Step();   // 고스트 HP 를 맞춘다(판정이 "이미 쓰러짐"을 보지 않게 살아 있는 값으로)

        ASSERT_TRUE(_left.Combat().Request(*left, right->GetUnitId(), Common::ESkill::Melee, kMelee, _now).has_value());
        ASSERT_TRUE(_right.Combat().Request(*right, left->GetUnitId(), Common::ESkill::Melee, kMelee, _now).has_value());
        Step();
        Step();
        EXPECT_TRUE(left->IsDead());
        EXPECT_TRUE(right->IsDead()) << "먼저 친 쪽을 가리지 않는다 -- 둘 다 쓰러진다";
    }

    // World 는 타격을 위치가 아니라 대상의 원래 존 번호로 고른다 -- 띠가 겹치는 다른 이웃에는 가지 않는다.
    TEST(GhostHitFilterTest, HitsGoOnlyToTheTargetsOwnZone)
    {
        Common::Z2WGhostSync sync{.zoneId = kRight, .channel = Common::kFirstChannel, .tickSeq = 3, .last = true};
        sync.hits = {Common::GhostHit{.attacker = UnitId{1}, .target = UnitId{2}, .targetZone = kLeft},
                     Common::GhostHit{.attacker = UnitId{1}, .target = UnitId{3}, .targetZone = Common::ZoneId{4}}};

        const auto left = Common::FilterGhostSyncFor(sync, kLeftRect, kLeft);
        ASSERT_EQ(left.hits.size(), 1u);
        EXPECT_EQ(left.hits.front().target, UnitId{2});

        const auto other = Common::FilterGhostSyncFor(sync, Common::ZoneRect{100.0f, 200.0f, 100.0f, 200.0f}, Common::ZoneId{3});
        EXPECT_TRUE(other.hits.empty());
    }

    // 테스트 몹: HP 가 바닥나도 쓰러지지 않고 다시 찬다. 깎인 양은 그대로 알린다.
    TEST(TestDummyTest, ImmortalCombatRefillsInsteadOfDying)
    {
        CombatComponent combat(30, std::nullopt, true);
        const auto hit = combat.TakeDamage(50, std::chrono::steady_clock::now());
        ASSERT_TRUE(hit.has_value());
        EXPECT_EQ(hit->damage, 30);
        EXPECT_EQ(hit->hpAfter, 30);
        EXPECT_FALSE(hit->killed);
        EXPECT_FALSE(combat.IsDead());
    }

    // 테스트 몹은 맞아도 쫓거나 때리지 않고 제자리에 선다.
    TEST_F(BoundaryCombatTest, DummyStandsStillWhenHit)
    {
        MonsterSpec spec = kMonsterSpec;
        spec.ai = EMonsterAi::Dummy;
        const auto dummy = AddMonster(_left, kMonster, 90.0f, 50.0f, spec);
        const auto hitter = AddPlayer(_left, 1, 93.0f, 50.0f);
        Step();
        for (int32_t round = 0; round < 6; ++round)
        {
            (void)_left.Combat().Request(*hitter, dummy->GetUnitId(), Common::ESkill::Melee, kMelee, _now + std::chrono::seconds{round});
            Step();
        }
        EXPECT_FALSE(dummy->IsDead()) << "체력 60 에 20 x 6 을 맞아도";
        EXPECT_FLOAT_EQ(dummy->GetPosition().x, 90.0f);
        EXPECT_EQ(HpOf(*hitter), Common::kPlayerMaxHp) << "때리지 않는다";
    }
}
