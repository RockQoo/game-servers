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
            if (!Core::Ruid::Initialized())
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
                zone->SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                      const std::vector<byte>& payload)
                {
                    if (packetId == PacketId::Z2CSkillNotify)
                    {
                        Common::Z2CSkillNotify skill{};
                        ASSERT_TRUE(Common::FromBytes(skill, payload));
                        for (const auto target : targets)
                        {
                            _skills[target].push_back(skill);
                        }
                        return;
                    }
                    if (packetId == PacketId::Z2CLevelUpNotify)
                    {
                        Common::Z2CLevelUpNotify levelUp{};
                        ASSERT_TRUE(Common::FromBytes(levelUp, payload));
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

        [[nodiscard]] std::shared_ptr<Player> AddPlayer(Zone& zone, const int64_t id, const float x, const float y,
                                                        const ClassSpec& classSpec = kTestClassSpec)
        {
            auto player = TestSupport::MakePlayer(zone.GetWorldLink(), Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, zone.GetZoneId(), x, y, classSpec);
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

        void Step()
        {
            _now += std::chrono::milliseconds{50};
            _left.Tick(UnitTickContext{0, 0.05f, _now, &_left});
            _right.Tick(UnitTickContext{0, 0.05f, _now, &_right});
            for (auto& chunk : std::exchange(_fromLeft, {}))
            {
                if (_tamperFromLeft)
                {
                    _tamperFromLeft(chunk);
                }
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

        [[nodiscard]] const std::vector<Common::Z2CSkillNotify>& SkillsSeenBy(const std::shared_ptr<Player>& player)
        {
            return _skills[player->GetClientSessionId()];
        }

        [[nodiscard]] const std::vector<Common::Z2CLevelUpNotify>& LevelUpsSeenBy(const std::shared_ptr<Player>& player)
        {
            return _levelUps[player->GetClientSessionId()];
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
        std::map<Core::SessionId, std::vector<Common::Z2CSkillNotify>> _skills;
        std::map<Core::SessionId, std::vector<Common::Z2CLevelUpNotify>> _levelUps;
        std::function<void(Common::Z2WGhostSync&)> _tamperFromLeft;   // 왼쪽 존 조각을 오른쪽에 넘기기 전에 고친다(링크가 깨진 바이트를 보낸 척)
    };

    // 판정 뒤 세 걸음: 오른쪽 틱(조각에 실음) -> 왼쪽 틱(깎고 통지를 조각에) -> 오른쪽 틱(때린 사람에게).
    TEST_F(BoundaryCombatTest, PlayerHitsAMonsterAcrossTheBoundaryAndSeesTheResult)
    {
        const auto monster = AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto watcher = AddPlayer(_left, 1, 90.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);   // 경계 너머, 몬스터와 6 떨어짐(근거리 5 + 여유 3 안)
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "몬스터가 오른쪽 존에 고스트로 들어왔다";
        EXPECT_EQ(_right.Units().FindUnit(UnitId{kMonster}), nullptr);

        const auto request = _right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now);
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

    // 경계 너머 PvP: 맞은 사람은 자기 존(판정한 존)의 번호가 붙은 통지를 받으므로 받는 쪽이 내 HP 로 쓴다(옛 존 통지로 거르지 않는다).
    TEST_F(BoundaryCombatTest, PlayerHitAcrossTheBoundaryGetsItsOwnZoneOnTheNotice)
    {
        const auto target = AddPlayer(_left, 1, 97.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(target->GetUnitId()));

        ASSERT_TRUE(_right.Combat().Request(*attacker, target->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();
        Step();
        EXPECT_EQ(HpOf(*target), kTestClassSpec.maxHp - kMelee.damage);
        ASSERT_EQ(AttacksSeenBy(target).size(), 1u) << "맞은 사람은 자기 존에서 바로 받는다";
        const auto& own = AttacksSeenBy(target).front();
        EXPECT_EQ(own.target, target->GetUnitId());
        EXPECT_EQ(own.targetHp, kTestClassSpec.maxHp - kMelee.damage);
        EXPECT_EQ(own.zoneId, target->GetZoneId()) << "맞은 사람의 존과 같아 내 HP 로 쓰인다";

        Step();
        ASSERT_EQ(AttacksSeenBy(attacker).size(), 1u);
        EXPECT_EQ(AttacksSeenBy(attacker).front().zoneId, kLeft) << "때린 사람에게도 판정한 존 번호 그대로 간다";
    }

    // 죽이지 않은 한 방은 대상 둘레 Near 에만 가므로 사거리 상한 + 여유가 시야 한 칸(25)을 넘으면 공격자가 Far 에 서서 못 받는다.
    // 대상은 칸 끝(99.5, 칸 [75,100))에 세워 칸 차이가 가장 크게 나는 자리를 본다.
    TEST_F(BoundaryCombatTest, AttackerAtTheRangeCapPlusSlackStillSeesItsOwnHit)
    {
        const auto skills = Core::CsvFile::Parse(
            std::format("id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets\n"
                        "4,cap,cap,single,target,{},0,0,0,0,1000,15,0,1\n",
                        Common::kMaxPlayerAttackRange),
            "skills.csv");
        SkillTable table;
        table.Load(skills);   // 상한값 그대로는 검증을 통과한다
        const auto* const skill = table.Find(TestSupport::kRangedSkill);
        ASSERT_NE(skill, nullptr);
        ASSERT_FLOAT_EQ(skill->range, Common::kMaxPlayerAttackRange);
        ClassSpec mageSpec = TestSupport::kTestMage;
        mageSpec.skills[0] = *skill;
        const auto* const mage = &mageSpec;

        constexpr float kTargetX = 99.5f;
        const float attackerX = kTargetX + mage->skills[0].range + Common::kGhostRangeSlack + Common::kClientLagSlack - 0.1f;
        (void)AddMonster(_left, kMonster, kTargetX, 50.0f, DummySpec());
        const auto attacker = AddPlayer(_right, 2, attackerX, 50.0f, *mage);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kRangedSkill, mage->skills[0], _now).has_value())
            << "사거리 + 여유 안이라 판정은 통과한다";
        Step();
        Step();
        Step();
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 1u) << "원래 존이 깎았다";
        EXPECT_EQ(AttacksSeenBy(attacker).size(), 1u)
            << "공격자(x " << attackerX << ")가 자기 피격 통지를 못 받았다 -- 대상(x " << kTargetX << ")의 Near 밖";
    }

    // 받는 사람은 통지 순간 위치로 다시 고르므로, 상한 + 여유가 한 칸 안이라는 것만으로는 판정 뒤 물러난 공격자를 덮지 못한다.
    TEST_F(BoundaryCombatTest, AttackerWhoStepsBackAfterTheRequestStillSeesItsOwnHit)
    {
        constexpr float kTargetX = 99.5f;   // 칸 [75,100)
        const ClassSpec mage = [] { ClassSpec spec = kTestClassSpec; spec.skills[0].range = Common::kMaxPlayerAttackRange; return spec; }();
        (void)AddMonster(_left, kMonster, kTargetX, 50.0f, DummySpec());
        const auto attacker = AddPlayer(_right, 2, 124.4f, 50.0f, mage);   // 칸 [100,125) = 대상의 Near
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, mage.skills[0], _now).has_value());
        attacker->Get<MoveComponent>().WLock()->Teleport(125.5f, 50.0f);   // 1.1 물러나 칸 [125,150) = 대상의 Far
        Step();
        Step();
        Step();
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 1u) << "원래 존이 깎았다";
        ASSERT_EQ(AttacksSeenBy(attacker).size(), 1u) << "물러난 공격자가 자기 피격 통지를 못 받았다";
        EXPECT_FLOAT_EQ(AttacksSeenBy(attacker).front().attackerAt.x, 124.4f) << "판정에 쓴 위치";
    }

    // 죽인 한 방은 5x5(SessionsVisible) 길이다: 고스트 이벤트의 visibleRange 경로에도 본인 더하기가 붙는지 본다.
    TEST_F(BoundaryCombatTest, AttackerOutsideTheTargetsFiveByFiveStillSeesItsKillingBlowOnce)
    {
        MonsterSpec fragile = kMonsterSpec;   // 한 방이면 쓰러진다(immortal 아님)
        fragile.maxHp = kMelee.damage;
        const auto monster = AddMonster(_left, kMonster, 97.0f, 50.0f, fragile);   // 칸 [75,100)
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        attacker->Get<MoveComponent>().WLock()->Teleport(160.0f, 50.0f);   // 칸 [150,175) = 대상과 칸 차이 3, 5x5 밖
        Step();
        Step();
        Step();
        EXPECT_TRUE(monster->IsDead()) << "원래 존이 쓰러뜨렸다";
        ASSERT_EQ(AttacksSeenBy(attacker).size(), 1u) << "5x5 밖으로 나간 공격자가 자기 죽인 한 방을 정확히 한 통 받아야 한다";
        EXPECT_EQ(AttacksSeenBy(attacker).front().targetHp, 0);
    }

    // 학살 숲 자리(시체 0·부활 0)의 몬스터가 띠 안에서 죽은 틱: 받는 존은 조각 상태에 없는 고스트를 지운 뒤 통지를 고르므로,
    // 그 틱 조각에 시체가 빠지면 옆 존 관찰자는 처치 통지 없이 사라짐만 받는다.
    TEST_F(BoundaryCombatTest, ZeroCorpseMonsterKilledInTheBandShowsItsKillAcrossTheBoundary)
    {
        static const MonsterSpec fragile = [] { MonsterSpec spec = kMonsterSpec; spec.maxHp = kMelee.damage; return spec; }();
        _left.SpawnMonsterAt(fragile, Common::Position{97.0f, 50.0f}, std::chrono::milliseconds{0}, std::chrono::milliseconds{0});
        const auto killer = AddPlayer(_left, 1, 94.0f, 50.0f);
        const auto watcher = AddPlayer(_right, 2, 110.0f, 50.0f);   // 칸 [100,125) = 몬스터 칸 [75,100)의 Near
        Step();
        Step();
        const auto monsterId = _left.Spawner().GetSlotUnit(0);
        ASSERT_TRUE(_right.IsGhost(monsterId));

        ASSERT_TRUE(_left.Combat().Request(*killer, monsterId, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();   // 왼쪽 Resolve 가 죽이고 그 틱 조각을 오른쪽에 넣는다
        Step();   // 오른쪽이 조각을 반영한다
        // 몬스터가 먼저 공격자를 때린 통지도 오므로 몬스터가 맞은 것만 본다.
        const auto seen = AttacksSeenBy(watcher)
            | std::views::filter([monsterId](const auto& attack) { return attack.target == monsterId; })
            | std::ranges::to<std::vector>();
        ASSERT_EQ(seen.size(), 1u) << "옆 존 관찰자가 처치 통지를 받아야 한다";
        EXPECT_EQ(seen.front().targetHp, 0);

        Step();
        Step();
        EXPECT_FALSE(_right.IsGhost(monsterId)) << "치운 뒤에는 옆 존에서도 사라진다";
    }

    // 대상 존(컨테이너에서 찾음)과 원래 존(고스트 루프, 공격자가 없어 건너뜀) 두 길을 합쳐 한 통이어야 한다.
    // 옮긴 공격자는 대상 Near 밖에 세워 둘레가 아니라 본인 더하기(AddAttackerSession)로 받는지 본다.
    TEST_F(BoundaryCombatTest, AttackerWhoMovesIntoTheTargetsZoneAfterTheRequestSeesItsHitOnce)
    {
        (void)AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));
        ASSERT_TRUE(_left.IsGhost(attacker->GetUnitId()));

        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        attacker->PrepareLeave(Common::ELeaveReason::Handoff);
        ASSERT_TRUE(_right.Units().RemoveUnit(attacker->GetUnitId()));
        const auto moved = AddPlayer(_left, 2, 20.0f, 50.0f);    // 같은 세션, 칸 [0,25) = 대상 칸 [75,100)과 3칸 차이
        ASSERT_EQ(moved->GetClientSessionId(), attacker->GetClientSessionId());
        Step();
        Step();
        Step();
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 1u) << "판정된 원격 타격은 지금 위치가 아니라 판정 결과로 들어간다";
        ASSERT_EQ(AttacksSeenBy(moved).size(), 1u) << "대상 존·원래 존 두 길을 합쳐 정확히 한 통";
        EXPECT_FLOAT_EQ(AttacksSeenBy(moved).front().attackerAt.x, 103.0f) << "판정에 쓴 위치";
    }

    // Zone::NotifyAttack 의 예외: 존 이동 중(퇴장 지시만 받고 아직 컨테이너에 있음)인 공격자에게는 본인 통지가 없다.
    // 공격자는 대상 Near 밖에 세워 둘레로 받는 길을 막는다.
    TEST_F(BoundaryCombatTest, AttackerCrossingZonesWhenTheResultArrivesGetsNoNoticeButTheHitLands)
    {
        const ClassSpec mage = [] { ClassSpec spec = kTestClassSpec; spec.skills[0].range = Common::kMaxPlayerAttackRange; return spec; }();
        const auto monster = AddMonster(_left, kMonster, 99.5f, 50.0f, DummySpec());   // 칸 [75,100)
        const auto attacker = AddPlayer(_right, 2, 124.4f, 50.0f, mage);              // 칸 [100,125) = 대상의 Near
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, mage.skills[0], _now).has_value());
        attacker->Get<MoveComponent>().WLock()->Teleport(125.5f, 50.0f);   // 칸 [125,150) = 대상의 Far
        Step();   // 오른쪽 존이 타격을 조각에 싣는다
        attacker->PrepareLeave(Common::ELeaveReason::Handoff);
        ASSERT_TRUE(attacker->IsCrossingZone());
        ASSERT_NE(_right.Units().FindUnit(attacker->GetUnitId()), nullptr);
        Step();
        Step();
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 1u) << "타격은 들어간다";
        EXPECT_EQ(HpOf(*monster), kMonsterSpec.maxHp - mage.skills[0].damage);
        EXPECT_TRUE(AttacksSeenBy(attacker).empty()) << "존 이동 중인 공격자에게는 본인 통지가 없다";
    }

    TEST_F(BoundaryCombatTest, UnreadableGhostAttackNoticeIsDroppedAndCounted)
    {
        (void)AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto hitter = AddPlayer(_left, 1, 93.0f, 50.0f);
        const auto watcher = AddPlayer(_right, 2, 103.0f, 50.0f);    // 몬스터 고스트의 Near
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        size_t tampered = 0;
        _tamperFromLeft = [&tampered](Common::Z2WGhostSync& chunk)
        {
            for (auto& event : chunk.events)
            {
                if (static_cast<PacketId>(event.innerPacketId) == PacketId::Z2CAttackNotify && !event.payload.empty())
                {
                    event.payload.resize(event.payload.size() / 2);   // 링크가 깨진 바이트를 보낸 척
                    ++tampered;
                }
            }
        };
        ASSERT_TRUE(_left.Combat().Request(*hitter, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();   // 왼쪽 존이 통지를 조각에 싣는다(여기서 자른다)
        ASSERT_EQ(tampered, 1u);
        EXPECT_EQ(AttacksSeenBy(hitter).size(), 1u) << "왼쪽 존 안 통지는 그대로";
        Step();
        EXPECT_TRUE(AttacksSeenBy(watcher).empty()) << "읽을 수 없는 통지는 클라이언트에 보내지 않는다";
        EXPECT_EQ(_right.GetUnreadableGhostNotifies(), 1u);
    }

    // 투사체(거리 20.5 / 속도 300 = 68ms)로 적용을 한 틱 늦춰, 그 사이 시야 갱신이 공격자의 새 칸을 격자에 반영하게 한다.
    TEST_F(BoundaryCombatTest, LocalAttackerGetsItsOwnHitOnceEvenOutsideTheTargetsNear)
    {
        const ClassSpec mage = []
        {
            ClassSpec spec = kTestClassSpec;
            spec.skills[0].range = Common::kMaxPlayerAttackRange;
            spec.skills[0].projectileSpeed = 300.0f;
            return spec;
        }();
        const auto target = AddMonster(_left, kMonster, 50.5f, 50.0f, DummySpec());   // 칸 [50,75)
        const auto stays = AddPlayer(_left, 1, 55.0f, 50.0f);                           // 같은 칸
        const auto leaves = AddPlayer(_left, 2, 30.0f, 50.0f, mage);                    // 칸 [25,50) = Near
        Step();

        ASSERT_TRUE(_left.Combat().Request(*stays, target->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        ASSERT_TRUE(_left.Combat().Request(*leaves, target->GetUnitId(), TestSupport::kMeleeSkill, mage.skills[0], _now).has_value());
        leaves->Get<MoveComponent>().WLock()->Teleport(24.0f, 50.0f);   // 칸 [0,25) = Far
        Step();   // 근거리 한 방은 아직 격자에서 Near 라 공격자도 본다. 이 틱 시야 갱신이 공격자를 Far 칸으로 옮긴다
        ASSERT_EQ(AttacksSeenBy(leaves).size(), 1u);
        Step();
        EXPECT_EQ(AttacksSeenBy(stays).size(), 2u) << "Near 안 사람은 두 한 방을 모두 한 번씩";
        ASSERT_EQ(AttacksSeenBy(leaves).size(), 2u) << "Far 로 나간 공격자도 자기 한 방은 받는다";
        EXPECT_EQ(AttacksSeenBy(leaves).back().attacker, leaves->GetUnitId());
    }

    // 고스트 대상은 사거리에 kGhostRangeSlack 을 더한다(플레이어 공격이라 kClientLagSlack 도).
    TEST_F(BoundaryCombatTest, GhostTargetsGetTheRangeSlackAndNothingMore)
    {
        (void)AddMonster(_left, kMonster, 95.0f, 50.0f);
        const auto inside = AddPlayer(_right, 2, 95.0f + kMelee.range + Common::kGhostRangeSlack + Common::kClientLagSlack - 0.1f, 50.0f);
        const auto outside = AddPlayer(_right, 3, 95.0f + kMelee.range + Common::kGhostRangeSlack + Common::kClientLagSlack + 0.1f, 50.0f);
        Step();
        Step();

        const auto tooFar = _right.Combat().Request(*outside, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now);
        ASSERT_FALSE(tooFar.has_value());
        EXPECT_EQ(tooFar.error(), Common::EAttackReject::OutOfRange);

        EXPECT_TRUE(_right.Combat().Request(*inside, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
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

    // 판정과 실어 보내기 사이에 고스트가 사라지는 경우(결정 ③).
    TEST_F(BoundaryCombatTest, HitOnAGhostThatVanishedIsDroppedAtTheSource)
    {
        (void)AddMonster(_left, kMonster, 97.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_left.Units().RemoveUnit(UnitId{kMonster}));
        Step();   // 왼쪽 조각에서 빠졌다. 오른쪽 존은 다음 틱에야 고스트를 지운다
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "아직은 남아 있어 판정은 통과한다";
        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());

        Step();
        EXPECT_FALSE(_right.IsGhost(UnitId{kMonster}));
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 0u);
        EXPECT_EQ(_right.GetOutgoingHitStats().dropped, 1u);
    }

    // 남겨 둔 고스트(존 이동으로 막 떠나 아직 아무 존도 이어받지 않음)는 판정을 통과하지만 보낼 존을 몰라 버린다(결정 ③).
    // 이 1초 동안은 쿨다운만 쓰고 거절 통지는 없다.
    TEST_F(BoundaryCombatTest, HitOnALingeringGhostIsDroppedAtTheSource)
    {
        const auto target = AddPlayer(_right, 1, 101.0f, 50.0f);
        const auto attacker = AddPlayer(_right, 2, 102.0f, 50.0f);
        Step();

        target->Get<MoveComponent>().WLock()->Teleport(98.0f, 50.0f);   // 경계를 넘은 자리에서
        target->PrepareLeave(Common::ELeaveReason::Handoff);
        ASSERT_TRUE(_right.Units().RemoveUnit(target->GetUnitId()));
        Step();
        ASSERT_TRUE(_right.IsGhost(target->GetUnitId())) << "남겨 둔 고스트";

        ASSERT_TRUE(_right.Combat().Request(*attacker, target->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 0u);
        EXPECT_EQ(_right.GetOutgoingHitStats().dropped, 1u);
    }

    // 막는 버그: 보낼 조각이 없는 존(ghost.route = off)에서 고스트를 때린 타격이 끝없이 쌓이고 어디에도 세지 않았다.
    TEST_F(BoundaryCombatTest, HitFromAZoneThatDoesNotSendGhostsIsDroppedNotQueued)
    {
        _right.SetGhostEnabled(false);
        (void)AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto attacker = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "보내기를 끈 존도 옆 존이 보낸 고스트는 받는다";

        ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();
        EXPECT_EQ(_right.GetOutgoingHitStats().dropped, 1u);
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 0u);

        // 쌓여 있지 않은지: 보내기를 다시 켜도 그 타격이 뒤늦게 실려 나가지 않는다.
        _right.SetGhostEnabled(true);
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster})) << "고스트가 남아 있어야 실릴 기회가 있다";
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 0u) << "버린 타격이 큐에 남아 있다가 실렸다";
        EXPECT_EQ(_right.GetOutgoingHitStats().dropped, 1u) << "큐에 남았다가 이번 틱에 다시 버려지지도 않는다";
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

    // 함정: 타격만 실린 조각(units 비어 있음)을 받는 존이 "고스트 없음"으로 읽어 지우면 안 된다.
    TEST_F(BoundaryCombatTest, HitsBeyondOneChunkAreSplitAndAllLandOnce)
    {
        constexpr int32_t kAttackers = 30;
        static_assert(kAttackers > static_cast<int32_t>(Common::Z2WGhostSync::kMaxHits));
        (void)AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        std::vector<std::shared_ptr<Player>> attackers;
        for (int32_t index = 0; index < kAttackers; ++index)
        {
            attackers.push_back(AddPlayer(_right, 100 + index, 101.0f, 47.0f + (0.2f * static_cast<float>(index))));
        }
        Step();
        Step();
        for (const auto& attacker : attackers)
        {
            ASSERT_TRUE(_right.Combat().Request(*attacker, UnitId{kMonster}, TestSupport::kMeleeSkill, kMelee, _now).has_value());
        }

        // Step 대신 오른쪽만 한 틱 돌려 조각을 들여다본다.
        _now += std::chrono::milliseconds{50};
        _right.Tick(UnitTickContext{0, 0.05f, _now, &_right});
        const auto chunks = std::exchange(_fromRight, {});
        ASSERT_EQ(chunks.size(), 2u);
        EXPECT_FALSE(chunks.front().last);
        EXPECT_TRUE(chunks.back().last);
        EXPECT_EQ(chunks.front().hits.size(), Common::Z2WGhostSync::kMaxHits);
        EXPECT_EQ(chunks.back().hits.size(), kAttackers - Common::Z2WGhostSync::kMaxHits);
        EXPECT_TRUE(chunks.back().units.empty()) << "두 번째 조각은 타격만";
        for (const auto& chunk : chunks)
        {
            _left.ReceiveGhostSync(Common::FilterGhostSyncFor(chunk, kLeftRect, kLeft));
        }

        _now += std::chrono::milliseconds{50};
        _left.Tick(UnitTickContext{0, 0.05f, _now, &_left});
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, static_cast<uint64_t>(kAttackers));
        EXPECT_EQ(_left.Combat().GetIncomingStats().dropped, 0u);
        for (const auto& attacker : attackers)
        {
            EXPECT_TRUE(_left.IsGhost(attacker->GetUnitId())) << "타격만 실린 조각이 고스트를 지우지 않는다";
        }
    }

    // 새 주인 존으로 넘겨주지 않는다(결정 ③).
    TEST_F(BoundaryCombatTest, IncomingHitForAMissingTargetIsDroppedAtTheTarget)
    {
        _left.ReceiveGhostSync(Common::W2ZGhostSync{
            .zoneId = kRight,
            .channel = Common::kFirstChannel,
            .tickSeq = 1,
            .last = true,
            .hits = {Common::GhostHit{.attacker = UnitId{2}, .target = UnitId{4242}, .targetZone = kLeft,
                                      .skill = TestSupport::kMeleeSkill, .damage = 20}},
        });
        Step();
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 0u);
        EXPECT_EQ(_left.Combat().GetIncomingStats().dropped, 1u);
    }

    // 막는 버그: 공격자 사망 검사를 Incoming 에도 적용해 이미 판정된 원격 타격을 조용히 버리고 집계에서도 뺐다(결정 ④·⑤).
    TEST_F(BoundaryCombatTest, IncomingHitStillLandsWhenTheAttackerMovedHereAndDied)
    {
        const auto target = AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto attacker = AddPlayer(_left, 2, 99.0f, 50.0f);   // 오른쪽에서 막 넘어온 공격자
        (void)attacker->Get<CombatComponent>().WLock()->TakeDamage(kTestClassSpec.maxHp, _now);
        ASSERT_TRUE(attacker->IsDead());

        _left.ReceiveGhostSync(Common::W2ZGhostSync{
            .zoneId = kRight,
            .channel = Common::kFirstChannel,
            .tickSeq = 1,
            .last = true,
            .hits = {Common::GhostHit{.attacker = attacker->GetUnitId(), .target = UnitId{kMonster}, .targetZone = kLeft,
                                      .skill = TestSupport::kMeleeSkill, .damage = kMelee.damage}},
        });
        Step();
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - kMelee.damage);
        EXPECT_EQ(_left.Combat().GetIncomingStats().applied, 1u);
        EXPECT_EQ(_left.Combat().GetIncomingStats().dropped, 0u);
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
        Step();   // 고스트 HP 를 맞춘다(판정이 옛 HP 로 보지 않게)

        ASSERT_TRUE(_left.Combat().Request(*left, right->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        ASSERT_TRUE(_right.Combat().Request(*right, left->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now).has_value());
        Step();
        Step();
        EXPECT_TRUE(left->IsDead());
        EXPECT_TRUE(right->IsDead()) << "먼저 친 쪽을 가리지 않는다 -- 둘 다 쓰러진다";
    }

    // 시전·투사체 통지도 시전자 둘레 통지라 시전자가 띠 안이면 고스트 이벤트로 옆 존에 간다.
    TEST_F(BoundaryCombatTest, CastAndProjectileNoticesReachObserversAcrossTheBoundary)
    {
        const auto mage = AddPlayer(_left, 1, 95.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        (void)AddMonster(_left, kMonster, 85.0f, 50.0f, DummySpec());
        const auto watcher = AddPlayer(_right, 2, 105.0f, 50.0f);
        Step();
        Step();

        ASSERT_TRUE(_left.Combat().RequestSkill(*mage, UnitId{kMonster}, TestSupport::CsvSkill(Common::SkillId{5}), _now));
        EXPECT_TRUE(SkillsSeenBy(watcher).empty()) << "옆 존 사람은 고스트 이벤트로 한 걸음 뒤에 본다";
        Step();
        Step();
        ASSERT_EQ(SkillsSeenBy(watcher).size(), 1u);
        EXPECT_EQ(SkillsSeenBy(watcher).front().phase, Common::ESkillPhase::CastStart);
        EXPECT_EQ(SkillsSeenBy(watcher).front().caster, mage->GetUnitId());
        EXPECT_FLOAT_EQ(SkillsSeenBy(watcher).front().aimAt.x, 85.0f);

        for (int32_t step = 0; step < 20; ++step)   // 시전 1초를 끝낸다(마력탄은 쿨다운이 따로다)
        {
            Step();
        }
        ASSERT_TRUE(_left.Combat().RequestSkill(*mage, UnitId{kMonster}, TestSupport::CsvSkill(Common::SkillId{4}), _now));
        Step();
        Step();
        ASSERT_EQ(SkillsSeenBy(watcher).size(), 2u);
        EXPECT_EQ(SkillsSeenBy(watcher).back().phase, Common::ESkillPhase::Launch);
        EXPECT_EQ(SkillsSeenBy(watcher).back().durationMs, 250) << "거리 10 / 초당 40";
    }

    TEST_F(BoundaryCombatTest, AreaSkillHitsGhostsThroughTheOutgoingPath)
    {
        const auto& cleave = TestSupport::CsvSkill(Common::SkillId{2});   // 부채꼴 120도, 반지름 7, 시전 300ms
        const auto first = AddMonster(_left, kMonster, 98.0f, 50.0f, DummySpec());
        const auto second = AddMonster(_left, kMonster + 1, 97.0f, 52.0f, DummySpec());
        const auto behind = AddMonster(_left, kMonster + 2, 90.0f, 50.0f, DummySpec());   // 13: 부채꼴 밖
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

    // 막는 버그: 원+대상(화염 폭발)을 사거리 + 지연 여유 끝에 조준하면 원(+ 여유)이 시전자 Near 밖 고스트를 덮었다.
    // 시전자 125.1(칸 [125,150)), 조준 15.4 <= 14 + 1.5, 고스트 99.3(칸 차이 2): 중심을 111.1 로 당기면 고스트까지 11.8 > 6 + 1.5 + 3.
    TEST_F(BoundaryCombatTest, TargetCircleNeverCoversAGhostOutsideTheCastersNear)
    {
        const auto& flame = TestSupport::CsvSkill(Common::SkillId{5});
        const auto ghostMonster = AddMonster(_left, kMonster, 99.3f, 50.0f, DummySpec());
        const auto mage = AddPlayer(_right, 2, 125.1f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto aimed = AddMonster(_right, kMonster + 1, 109.7f, 50.0f, DummySpec());
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_right.Combat().RequestSkill(*mage, aimed->GetUnitId(), flame, _now)) << "조준 15.4 <= 사거리 14 + 지연 여유 1.5";
        ASSERT_EQ(SkillsSeenBy(mage).size(), 1u);
        const auto start = SkillsSeenBy(mage).front();
        ASSERT_EQ(start.phase, Common::ESkillPhase::CastStart);
        const auto area = SkillArea::For(flame, start.casterAt, start.aimAt);
        const bool covers = area.Contains(ghostMonster->GetPosition(), Common::kClientLagSlack + Common::kGhostRangeSlack);

        for (int32_t step = 0; step < 30; ++step)
        {
            Step();
        }
        ASSERT_FALSE(covers) << "당긴 원이 고스트를 덮는다 -- 조준점 x " << start.aimAt.x;
        EXPECT_EQ(HpOf(*aimed), kMonsterSpec.maxHp - flame.damage) << "조준한 대상은 언제나 원 안";
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 0u);
        EXPECT_EQ(HpOf(*ghostMonster), kMonsterSpec.maxHp);
    }

    // 위 테스트의 반대쪽: 위만으로는 고스트를 아예 빼는 회귀도 통과한다.
    // 시전자 120, 조준 105.5(14.5 <= 14 + 1.5)라 중심을 106 으로 당기고, 고스트 97(시전자 Near)까지 9 <= 6 + 1.5 + 3.
    TEST_F(BoundaryCombatTest, PulledTargetCircleThatCoversAGhostHitsIt)
    {
        const auto& flame = TestSupport::CsvSkill(Common::SkillId{5});
        const auto ghostMonster = AddMonster(_left, kMonster, 97.0f, 50.0f, DummySpec());
        const auto mage = AddPlayer(_right, 2, 120.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto aimed = AddMonster(_right, kMonster + 1, 105.5f, 50.0f, DummySpec());
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(UnitId{kMonster}));

        ASSERT_TRUE(_right.Combat().RequestSkill(*mage, aimed->GetUnitId(), flame, _now));
        ASSERT_EQ(SkillsSeenBy(mage).size(), 1u);
        const auto start = SkillsSeenBy(mage).front();
        ASSERT_EQ(start.phase, Common::ESkillPhase::CastStart);
        EXPECT_NEAR(start.aimAt.x, 106.0f, 0.01f) << "중심을 사거리 안으로 당겼다";
        const auto area = SkillArea::For(flame, start.casterAt, start.aimAt);
        ASSERT_TRUE(area.Contains(ghostMonster->GetPosition(), Common::kClientLagSlack + Common::kGhostRangeSlack));

        for (int32_t step = 0; step < 30; ++step)
        {
            Step();
        }
        EXPECT_EQ(HpOf(*aimed), kMonsterSpec.maxHp - flame.damage);
        EXPECT_EQ(_right.GetOutgoingHitStats().sent, 1u) << "덮인 고스트를 원래 존으로 보냈다";
        EXPECT_EQ(HpOf(*ghostMonster), kMonsterSpec.maxHp - flame.damage);
    }

    // 두 걸음: 왼쪽 틱(조각에 실음) -> 오른쪽 틱(고스트 둘레로).
    TEST_F(BoundaryCombatTest, LevelUpInTheBandReachesNearAndFarWatchersAcrossTheBoundary)
    {
        const auto leveler = AddPlayer(_left, 1, 97.0f, 50.0f);         // 띠 안(오른쪽 존 격자 칸 1)
        const auto nearWatcher = AddPlayer(_right, 2, 110.0f, 50.0f);   // 칸 2, 고스트와 Near
        const auto farWatcher = AddPlayer(_right, 3, 140.0f, 50.0f);    // 칸 3, 고스트와 Far
        Step();
        Step();
        ASSERT_TRUE(_right.IsGhost(leveler->GetUnitId()));

        PlayerLevel::GrantKillExp(*leveler, _left, 100);   // 1 -> 2 에 100(kTestLevels)
        ASSERT_EQ(leveler->Get<LevelModel>().Get().level, 2);
        ASSERT_EQ(LevelUpsSeenBy(leveler).size(), 1u) << "왼쪽 존 안(본인)은 바로 받는다";

        Step();
        EXPECT_TRUE(LevelUpsSeenBy(nearWatcher).empty()) << "오른쪽 존은 다음 틱에 반영한다";
        Step();
        ASSERT_EQ(LevelUpsSeenBy(nearWatcher).size(), 1u) << "옆 존 Near 관찰자에게 한 통";
        EXPECT_EQ(LevelUpsSeenBy(nearWatcher).front().unitId, leveler->GetUnitId());
        EXPECT_EQ(LevelUpsSeenBy(nearWatcher).front().level, 2);
        ASSERT_EQ(LevelUpsSeenBy(farWatcher).size(), 1u) << "레벨 업은 Far 관찰자까지 한 통";
        EXPECT_EQ(LevelUpsSeenBy(farWatcher).front().maxHp, LevelUpsSeenBy(leveler).front().maxHp);
        EXPECT_EQ(LevelUpsSeenBy(leveler).size(), 1u) << "본인에게 다시 돌아오지 않는다";
    }

    TEST_F(BoundaryCombatTest, LevelUpOutsideTheBandStaysInItsZone)
    {
        const auto leveler = AddPlayer(_left, 1, 40.0f, 50.0f);         // 띠(x 50~100) 밖
        const auto watcher = AddPlayer(_right, 2, 103.0f, 50.0f);
        Step();
        Step();
        ASSERT_FALSE(_right.IsGhost(leveler->GetUnitId()));

        PlayerLevel::GrantKillExp(*leveler, _left, 100);
        ASSERT_EQ(LevelUpsSeenBy(leveler).size(), 1u);
        Step();
        Step();
        EXPECT_TRUE(LevelUpsSeenBy(watcher).empty()) << "띠 밖 레벨 업은 옆 존에 가지 않는다";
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

        const auto other = Common::FilterGhostSyncFor(sync, Common::ZoneRect{100.0f, 200.0f, 100.0f, 200.0f}, Common::ZoneId{3});
        EXPECT_TRUE(other.hits.empty());
    }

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

    TEST_F(BoundaryCombatTest, DummyStandsStillWhenHit)
    {
        MonsterSpec spec = kMonsterSpec;
        spec.ai = EMonsterAi::Dummy;
        const auto dummy = AddMonster(_left, kMonster, 90.0f, 50.0f, spec);
        const auto hitter = AddPlayer(_left, 1, 93.0f, 50.0f);
        Step();
        for (int32_t round = 0; round < 6; ++round)
        {
            (void)_left.Combat().Request(*hitter, dummy->GetUnitId(), TestSupport::kMeleeSkill, kMelee, _now + std::chrono::seconds{round});
            Step();
        }
        EXPECT_FALSE(dummy->IsDead()) << "체력 60 에 20 x 6 을 맞아도";
        EXPECT_FLOAT_EQ(dummy->GetPosition().x, 90.0f);
        EXPECT_EQ(HpOf(*hitter), kTestClassSpec.maxHp) << "때리지 않는다";
    }
}
