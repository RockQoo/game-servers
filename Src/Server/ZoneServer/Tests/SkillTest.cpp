#include <gtest/gtest.h>

#include "TestClasses.h"
#include "TestPlayer.h"

#include "Data/SkillTable.h"
#include "Monster/Monster.h"
#include "Player/Player.h"
#include "Unit/CombatComponent.h"
#include "Unit/MoveComponent.h"
#include "Zone/SkillArea.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 경계 너머(고스트 이벤트·Outgoing)는 존 둘을 잇는 BoundaryCombatTest 에 있다.
namespace
{
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    using Common::EAttackReject;
    using Common::ESkillPhase;
    using Common::ESkillShape;
    using Common::Position;
    using Common::SkillId;
    using Common::SkillSpec;
    using Common::UnitId;

    constexpr std::string_view kHeader =
        "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets\n";

    [[nodiscard]] SkillTable LoadSkills(const std::string_view rows)
    {
        SkillTable table;
        table.Load(Core::CsvFile::Parse(std::string(kHeader) + std::string(rows), "skills.csv"));
        return table;
    }

    // ── 표 ─────────────────────────────────────────────────────────────

    // ── 모양 ───────────────────────────────────────────────────────────

    constexpr float kEps = 0.01f;

    TEST(SkillAreaTest, CircleBoundaryAndSlack)
    {
        const SkillSpec spec{
            .range = 0.0f, .shape = ESkillShape::Circle, .origin = Common::ESkillOrigin::Self, .size = 8.0f};
        const auto area = SkillArea::For(spec, Position{50.0f, 50.0f}, Position{50.0f, 50.0f});
        EXPECT_TRUE(area.Contains(Position{50.0f, 50.0f}, 0.0f));
        EXPECT_TRUE(area.Contains(Position{58.0f, 50.0f}, 0.0f)) << "반지름 위는 안";
        EXPECT_FALSE(area.Contains(Position{58.0f + kEps, 50.0f}, 0.0f));
        EXPECT_TRUE(area.Contains(Position{59.5f, 50.0f}, 1.5f)) << "여유만큼 넓다";
        EXPECT_FALSE(area.Contains(Position{59.5f + kEps, 50.0f}, 1.5f));

        const SkillSpec atTarget{
            .range = 14.0f, .shape = ESkillShape::Circle, .origin = Common::ESkillOrigin::Target, .size = 6.0f};
        const auto aimed = SkillArea::For(atTarget, Position{0.0f, 0.0f}, Position{10.0f, 0.0f});
        EXPECT_TRUE(aimed.Contains(Position{16.0f, 0.0f}, 0.0f));
        EXPECT_FALSE(aimed.Contains(Position{3.0f, 0.0f}, 0.0f)) << "시전자 곁은 원 밖";
    }

    // 부채꼴 120도(반각 60), 반지름 7, +x 쪽.
    TEST(SkillAreaTest, FanBoundaryAndSlack)
    {
        const SkillSpec spec{.range = 6.0f, .shape = ESkillShape::Fan, .origin = Common::ESkillOrigin::Self,
                             .size = 7.0f, .angleDeg = 120.0f};
        const auto area = SkillArea::For(spec, Position{0.0f, 0.0f}, Position{5.0f, 0.0f});
        const auto at = [](const float degrees, const float radius)
        {
            const float rad = degrees * std::numbers::pi_v<float> / 180.0f;
            return Position{std::cos(rad) * radius, std::sin(rad) * radius};
        };
        EXPECT_TRUE(area.Contains(at(0.0f, 7.0f), 0.0f)) << "정면 반지름 위";
        EXPECT_FALSE(area.Contains(at(0.0f, 7.0f + kEps), 0.0f));
        EXPECT_TRUE(area.Contains(at(59.5f, 5.0f), 0.0f)) << "반각 안";
        EXPECT_FALSE(area.Contains(at(60.5f, 5.0f), 0.0f)) << "반각 밖";
        EXPECT_FALSE(area.Contains(at(180.0f, 1.0f), 0.0f)) << "등 뒤";

        // 여유: 변에서 여유 안이면 안, 등 뒤도 꼭짓점에서 여유 안이면 안.
        EXPECT_TRUE(area.Contains(at(60.0f + 10.0f, 5.0f), 1.0f)) << "변에서 5 x sin(10도) = 0.87 < 1";
        EXPECT_FALSE(area.Contains(at(60.0f + 15.0f, 5.0f), 1.0f)) << "변에서 5 x sin(15도) = 1.29 > 1";
        EXPECT_TRUE(area.Contains(at(180.0f, 0.9f), 1.0f));
        EXPECT_TRUE(area.Contains(at(0.0f, 7.9f), 1.0f));
        EXPECT_FALSE(area.Contains(at(0.0f, 8.0f + kEps), 1.0f));
    }

    // 직선 길이 10, 폭 3(반폭 1.5), +y 쪽.
    TEST(SkillAreaTest, LineBoundaryAndSlack)
    {
        const SkillSpec spec{.range = 10.0f, .shape = ESkillShape::Line, .origin = Common::ESkillOrigin::Self,
                             .size = 10.0f, .width = 3.0f};
        const auto area = SkillArea::For(spec, Position{0.0f, 0.0f}, Position{0.0f, 4.0f});
        EXPECT_TRUE(area.Contains(Position{0.0f, 0.0f}, 0.0f));
        EXPECT_TRUE(area.Contains(Position{1.5f, 10.0f}, 0.0f)) << "끝 모서리";
        EXPECT_FALSE(area.Contains(Position{1.5f + kEps, 5.0f}, 0.0f));
        EXPECT_FALSE(area.Contains(Position{0.0f, 10.0f + kEps}, 0.0f));
        EXPECT_FALSE(area.Contains(Position{0.0f, -kEps}, 0.0f)) << "시전자 뒤";
        EXPECT_TRUE(area.Contains(Position{2.0f, 10.0f}, 0.5f)) << "여유는 사방으로";
        EXPECT_TRUE(area.Contains(Position{0.0f, 10.5f}, 0.5f));
        EXPECT_TRUE(area.Contains(Position{0.0f, -0.5f}, 0.5f));
        EXPECT_FALSE(area.Contains(Position{2.0f + kEps, 5.0f}, 0.5f));

        // 모서리는 둥글다: 그래야 여유를 준 모양 전체가 시전자에서 Reach() + 여유 안이다.
        EXPECT_TRUE(area.Contains(Position{1.5f + 0.35f, 10.0f + 0.35f}, 0.5f)) << "모서리에서 0.49";
        EXPECT_FALSE(area.Contains(Position{2.0f, 10.5f}, 0.5f)) << "모서리에서 0.71";
    }

    // 범위 대상 찾기를 시전자 Near 로 끝내는 전제다. 원+대상은 For 가 조준점을 사거리 안으로 당겨야 성립한다.
    TEST(SkillAreaTest, EverythingInsideTheSlackedShapeIsWithinReachPlusSlack)
    {
        constexpr float kSlack = Common::kClientLagSlack + Common::kGhostRangeSlack;
        const Position caster{0.0f, 0.0f};
        for (const auto id : {2, 3, 5, 6, 20})
        {
            const auto& spec = TestSupport::CsvSkill(SkillId{static_cast<uint8_t>(id)});
            // 조준점은 FindAim 이 받아 주는 가장 먼 곳(사거리 + 지연 여유).
            const auto area = SkillArea::For(spec, caster, Position{spec.range + Common::kClientLagSlack, 0.0f});
            const float limit = spec.Reach() + kSlack + kEps;
            for (int32_t degrees = 0; degrees < 360; degrees += 3)
            {
                const float rad = static_cast<float>(degrees) * std::numbers::pi_v<float> / 180.0f;
                const Position at{std::cos(rad) * limit, std::sin(rad) * limit};
                EXPECT_FALSE(area.Contains(at, kSlack)) << "기술 " << id << " 각 " << degrees << " 거리 " << limit;
            }
        }
    }

    // ── 존 안의 시전·투사체 ──────────────────────────────────────────────

    // 과녁: 곁의 사람을 쫓아가 때리면 위치·통지가 섞인다.
    [[nodiscard]] MonsterSpec DummySpec()
    {
        MonsterSpec spec = kMonsterSpec;
        spec.ai = EMonsterAi::Dummy;
        return spec;
    }

    class SkillZoneTest : public ::testing::Test
    {
    protected:
        SkillZoneTest()
        {
            _zone.SetFanoutObserverForTest([this](const std::vector<Core::SessionId>& targets, const PacketId packetId,
                                                  const std::vector<byte>& payloadBytes)
            {
                if (packetId != PacketId::Z2CSkillNotify)
                {
                    return;
                }
                Common::Z2CSkillNotify notify{};
                ASSERT_TRUE(Common::TryFromBytes(notify, payloadBytes));
                _notifies.push_back(notify);
                _notifiedSessions.push_back(targets);
                if (_onSkillNotify)
                {
                    _onSkillNotify(notify);
                }
            });
        }

        [[nodiscard]] Player::SPtr AddPlayer(const int64_t id, const float x, const float y, const ClassSpec& classSpec)
        {
            auto player = TestSupport::MakePlayer(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                  Common::PlayerId{id}, Common::ZoneId{1}, x, y, classSpec);
            (void)_zone.Units().TryAddUnit(player);
            return player;
        }

        [[nodiscard]] Monster::SPtr AddMonster(const int64_t id, const float x, const float y,
                                               const MonsterSpec& spec = DummySpec())
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Position{x, y}, spec);
            (void)_zone.Units().TryAddUnit(monster);
            return monster;
        }

        // 범위 대상 찾기는 시전자 Near(격자)를 보므로 먼저 편입한다.
        void Settle() { _zone.Tick(UnitTickContext{0, 0.05f, _start, &_zone}); }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }
        [[nodiscard]] static bool IsCasting(const Unit& unit)
        {
            return unit.Get<CombatComponent>()->GetStateView().isCasting;
        }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
        Clock::time_point _start{Clock::now()};
        std::vector<Common::Z2CSkillNotify> _notifies;
        std::vector<std::vector<Core::SessionId>> _notifiedSessions;
        // 통지가 팬아웃되는 그 순간에 본다(큐 상태 확인)
        std::function<void(const Common::Z2CSkillNotify&)> _onSkillNotify;
    };

    // 끝날 때 판정 중심은 지금 대상 자리가 아니라 시전 시작 때의 조준점이다.
    TEST_F(SkillZoneTest, CastStartsWithANoticeAndLandsWhenItEnds)
    {
        const auto& flame = TestSupport::CsvSkill(SkillId{5});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto watcher = AddPlayer(2, 40.0f, 50.0f, TestSupport::kTestClassSpec);
        const auto target = AddMonster(100, 60.0f, 50.0f);
        // 조준점에서 4.5: 원(6) 안
        const auto beside = AddMonster(101, 64.0f, 52.0f);
        // 10: 원 밖
        const auto outside = AddMonster(102, 70.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), flame, _start));
        ASSERT_EQ(_notifies.size(), 1u);
        const auto& start = _notifies.front();
        EXPECT_EQ(start.phase, ESkillPhase::CastStart);
        EXPECT_EQ(start.caster, mage->GetUnitId());
        EXPECT_EQ(start.target, target->GetUnitId());
        EXPECT_EQ(start.skill, SkillId{5});
        EXPECT_EQ(start.durationMs, 1000);
        EXPECT_FLOAT_EQ(start.aimAt.x, 60.0f);
        EXPECT_TRUE(std::ranges::contains(_notifiedSessions.front(), watcher->GetClientSessionId())) << "둘레 사람이 시전을 본다";
        EXPECT_TRUE(IsCasting(*mage));
        EXPECT_EQ(_zone.Combat().GetCastingCount(), 1u);

        EXPECT_EQ(_zone.Combat()
                      .RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{4}), _start + 10ms)
                      .error(),
                  EAttackReject::Casting) << "시전 중엔 다른 기술도 못 쓴다";

        _zone.Combat().Resolve(_start + 999ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "시전이 끝나기 전엔 판정하지 않는다";

        // 시전 중 대상이 원 밖으로 피했다
        target->Get<MoveComponent>().WLock()->Teleport(80.0f, 50.0f);
        _zone.Combat().Resolve(_start + 1000ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "피한 대상은 맞지 않는다(조준점은 시전 시작 때)";
        EXPECT_EQ(HpOf(*beside), kMonsterSpec.maxHp - flame.damage);
        EXPECT_EQ(HpOf(*outside), kMonsterSpec.maxHp);
        EXPECT_FALSE(IsCasting(*mage));
        EXPECT_EQ(_zone.Combat().GetCastingCount(), 0u);

        EXPECT_EQ(_zone.Combat().RequestSkill(*mage, beside->GetUnitId(), flame, _start + 1100ms).error(),
                  EAttackReject::Cooldown) << "쿨다운은 시전 시작 때부터";
        EXPECT_TRUE(_zone.Combat().RequestSkill(*mage, beside->GetUnitId(), flame, _start + 6000ms));
    }

    TEST_F(SkillZoneTest, MovingCancelsTheCast)
    {
        // 직선, 시전 500ms
        const auto& thrust = TestSupport::CsvSkill(SkillId{3});
        const auto knight = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 55.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), thrust, _start));
        knight->Get<MoveComponent>().WLock()->Teleport(50.0f + Common::kCastMoveTolerance - 0.05f, 50.0f);
        _zone.Combat().Resolve(_start + 100ms);
        EXPECT_TRUE(IsCasting(*knight)) << "허용 안의 흔들림은 취소하지 않는다";

        knight->Get<MoveComponent>().WLock()->Teleport(50.0f + Common::kCastMoveTolerance + 0.05f, 50.0f);
        _zone.Combat().Resolve(_start + 200ms);
        EXPECT_FALSE(IsCasting(*knight));
        ASSERT_EQ(_notifies.size(), 2u);
        EXPECT_EQ(_notifies.back().phase, ESkillPhase::CastCancel);
        EXPECT_EQ(_notifies.back().skill, SkillId{3});

        _zone.Combat().Resolve(_start + 600ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "취소된 시전은 판정하지 않는다";
        EXPECT_EQ(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), thrust, _start + 700ms).error(),
                  EAttackReject::Cooldown);
        EXPECT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), TestSupport::CsvSkill(SkillId{1}),
                                                _start + 700ms)) << "취소 뒤엔 다른 기술을 쓸 수 있다";

        const auto stats = _zone.Combat().TakeCastStats();
        EXPECT_EQ(stats.started, 1u);
        EXPECT_EQ(stats.canceled, 1u);
        EXPECT_EQ(stats.fired, 0u);
    }

    TEST_F(SkillZoneTest, DyingCancelsTheCast)
    {
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{6}), _start));
        (void)mage->Get<CombatComponent>().WLock()->TakeDamage(1000, _start);
        _zone.Combat().Resolve(_start + 1s);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp);
        ASSERT_FALSE(_notifies.empty());
        EXPECT_EQ(_notifies.back().phase, ESkillPhase::CastCancel);
    }

    TEST_F(SkillZoneTest, LineHitsMonstersAlongItUpToMaxTargets)
    {
        auto lance = TestSupport::CsvSkill(SkillId{6});
        lance.maxTargets = 2;
        ClassSpec mageSpec = TestSupport::CsvClass(Common::ECharacterClass::Mage);
        mageSpec.skills[2] = lance;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, mageSpec);
        // 직선 위의 다른 플레이어
        const auto ally = AddPlayer(2, 34.0f, 50.0f, TestSupport::kTestClassSpec);
        const auto first = AddMonster(100, 36.0f, 50.0f);
        const auto second = AddMonster(101, 40.0f, 51.0f);
        // 셋째라 max_targets(2) 밖
        const auto third = AddMonster(102, 44.0f, 50.0f);
        // 직선 폭(2.5) 밖
        const auto aside = AddMonster(103, 38.0f, 54.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, third->GetUnitId(), lance, _start));
        _zone.Combat().Resolve(_start + 600ms);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - lance.damage);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp - lance.damage);
        EXPECT_EQ(HpOf(*third), kMonsterSpec.maxHp) << "가까운 둘까지만";
        EXPECT_EQ(HpOf(*aside), kMonsterSpec.maxHp);
        EXPECT_EQ(HpOf(*ally), TestSupport::kTestClassSpec.maxHp) << "플레이어 기술은 플레이어를 맞히지 않는다";
    }

    TEST_F(SkillZoneTest, ProjectileLaunchesThenHitsAfterItsFlightTime)
    {
        const auto& bolt = TestSupport::CsvSkill(SkillId{4});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        // 20 -> 500ms
        const auto target = AddMonster(100, 70.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), bolt, _start));
        ASSERT_EQ(_notifies.size(), 1u);
        EXPECT_EQ(_notifies.front().phase, ESkillPhase::Launch);
        EXPECT_EQ(_notifies.front().durationMs, 500);
        EXPECT_FLOAT_EQ(_notifies.front().aimAt.x, 70.0f);
        EXPECT_FALSE(IsCasting(*mage)) << "투사체는 시전이 없다";

        (void)mage->Get<CombatComponent>().WLock()->TakeDamage(1000, _start + 100ms);
        _zone.Combat().Resolve(_start + 499ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "아직 날아가는 중";
        _zone.Combat().Resolve(_start + 500ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - bolt.damage) << "쏜 사람이 쓰러져도 이미 떠난 투사체는 닿는다";
    }

}
