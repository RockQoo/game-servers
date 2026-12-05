#include <gtest/gtest.h>

#include "TestClasses.h"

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

// 기술(Data/skills.csv): 표 읽기·검증, 모양(SkillArea) 경계값, 시전(시작·취소·끝날 때 판정), 투사체(날아간 뒤 판정), 보스 광역.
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

    // 실제 Data/skills.csv 가 읽히고, 테스트가 쓰는 표(TestSupport::kTestSkillsCsv)와 수치가 같다.
    TEST(SkillTableTest, RealSkillsCsvLoadsAndMatchesTheTestTable)
    {
        const auto path = std::filesystem::path(__FILE__).parent_path() / ".." / ".." / ".." / "Data" / "skills.csv";
        ASSERT_TRUE(std::filesystem::exists(path)) << path.string();
        SkillTable real;
        real.Load(Core::CsvFile::Load(path.string()));

        const auto test = LoadSkills(TestSupport::kTestSkillsCsv.substr(kHeader.size()));
        ASSERT_EQ(real.All().size(), test.All().size());
        for (const auto& [a, b] : std::views::zip(real.All(), test.All()))
        {
            EXPECT_EQ(a.id, b.id);
            EXPECT_EQ(a.shape, b.shape) << a.id.Value();
            EXPECT_EQ(a.origin, b.origin) << a.id.Value();
            EXPECT_FLOAT_EQ(a.range, b.range) << a.id.Value();
            EXPECT_FLOAT_EQ(a.size, b.size) << a.id.Value();
            EXPECT_FLOAT_EQ(a.angleDeg, b.angleDeg) << a.id.Value();
            EXPECT_FLOAT_EQ(a.width, b.width) << a.id.Value();
            EXPECT_EQ(a.castMs, b.castMs) << a.id.Value();
            EXPECT_EQ(a.cooldownMs, b.cooldownMs) << a.id.Value();
            EXPECT_EQ(a.damage, b.damage) << a.id.Value();
            EXPECT_FLOAT_EQ(a.projectileSpeed, b.projectileSpeed) << a.id.Value();
            EXPECT_EQ(a.maxTargets, b.maxTargets) << a.id.Value();
        }

        const auto* const slam = real.Find(SkillId{20});
        ASSERT_NE(slam, nullptr);
        EXPECT_EQ(slam->shape, ESkillShape::Circle);
        EXPECT_FALSE(slam->NeedsTarget()) << "자기 둘레 원은 대상이 없다";
        EXPECT_EQ(real.Find(SkillId{7}), nullptr);
        EXPECT_TRUE(std::ranges::is_sorted(real.All(), {}, [](const SkillSpec& s) { return s.id.Value(); })) << "id 순서";
    }

    // 틀린 줄은 파일:줄·열과 함께 던진다. 모양마다 맞는 열 조합만 받는다.
    TEST(SkillTableTest, BadRowsStopWithFileLineAndColumn)
    {
        const auto expectThrow = [](const std::string_view rows, const std::string_view expected)
        {
            try
            {
                (void)LoadSkills(rows);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
        };

        expectThrow("1,a,a,cone,target,5,0,0,0,0,600,20,0,1\n", "skills.csv:2 shape 모르는 모양: 'cone'");
        expectThrow("1,a,a,single,self,5,0,0,0,0,600,20,0,1\n", "skills.csv:2 origin single 은 target");
        expectThrow("1,a,a,single,target,5,3,0,0,0,600,20,0,1\n", "skills.csv:2 size single 은 size·angle·width 가 0");
        expectThrow("1,a,a,single,target,5,0,0,0,0,600,20,0,2\n", "skills.csv:2 max_targets single 은 1");
        expectThrow("1,a,a,circle,self,5,8,0,0,0,600,20,0,4\n", "skills.csv:2 range circle+self 는 대상이 없어 0");
        expectThrow("1,a,a,fan,self,6,0,90,0,0,600,20,0,4\n", "skills.csv:2 size fan·line 은 크기가 있어야");
        expectThrow("1,a,a,fan,self,8,7,90,0,0,600,20,0,4\n", "skills.csv:2 range fan·line 의 사거리는 0 보다 크고 size 이하");
        expectThrow("1,a,a,fan,self,6,7,0,0,0,600,20,0,4\n", "skills.csv:2 angle fan 은 0 보다 크고 360 이하");
        expectThrow("1,a,a,line,self,6,7,0,0,0,600,20,0,4\n", "skills.csv:2 width line 은 폭이 있고");
        expectThrow("1,a,a,circle,target,10,4,0,0,0,600,20,30,4\n", "skills.csv:2 projectile_speed 투사체는 single 만");
        expectThrow("1,a,a,single,target,5,0,0,0,0,600,20,0,0\n", "skills.csv:2 max_targets");
        expectThrow("255,a,a,single,target,5,0,0,0,0,600,20,0,1\n", "skills.csv:2 id") ;
        expectThrow("1,a,a,single,target,5,0,0,0,0,600,20,0,1\n1,b,b,single,target,5,0,0,0,0,600,20,0,1\n", "skills.csv:3 id id 1 가 겹친다");
    }

    // 닿는 곳(Reach) 상한 = kMaxPlayerAttackRange(시야 한 칸 - 고스트 여유 - 지연 여유). 원+대상은 사거리 + 반지름까지 닿는다.
    TEST(SkillTableTest, ReachIsCappedSoHitNoticesStayInsideOneCell)
    {
        constexpr float kCap = Common::kMaxPlayerAttackRange;
        EXPECT_FLOAT_EQ(kCap, 20.5f);

        EXPECT_EQ(SkillTable::Validate(SkillSpec{.range = kCap, .cooldownMs = 600, .damage = 1, .id = SkillId{1}, .maxTargets = 1}), "");
        EXPECT_TRUE(SkillTable::Validate(SkillSpec{.range = kCap + 0.1f, .cooldownMs = 600, .damage = 1, .id = SkillId{1}, .maxTargets = 1})
                        .starts_with("range 닿는 곳"));

        const SkillSpec circleAtTarget{.range = 14.5f, .cooldownMs = 600, .damage = 1, .id = SkillId{1}, .shape = ESkillShape::Circle,
                                       .origin = Common::ESkillOrigin::Target, .size = 6.0f, .maxTargets = 4};
        EXPECT_EQ(SkillTable::Validate(circleAtTarget), "") << "14.5 + 6 = 20.5";
        auto tooFar = circleAtTarget;
        tooFar.size = 6.1f;
        EXPECT_TRUE(SkillTable::Validate(tooFar).starts_with("range")) << "14.5 + 6.1 > 20.5";
    }

    // ── 모양 ───────────────────────────────────────────────────────────

    constexpr float kEps = 0.01f;

    TEST(SkillAreaTest, CircleBoundaryAndSlack)
    {
        const SkillSpec spec{.range = 0.0f, .shape = ESkillShape::Circle, .origin = Common::ESkillOrigin::Self, .size = 8.0f};
        const auto area = SkillArea::For(spec, Position{50.0f, 50.0f}, Position{50.0f, 50.0f});
        EXPECT_TRUE(area.Contains(Position{50.0f, 50.0f}, 0.0f));
        EXPECT_TRUE(area.Contains(Position{58.0f, 50.0f}, 0.0f)) << "반지름 위는 안";
        EXPECT_FALSE(area.Contains(Position{58.0f + kEps, 50.0f}, 0.0f));
        EXPECT_TRUE(area.Contains(Position{59.5f, 50.0f}, 1.5f)) << "여유만큼 넓다";
        EXPECT_FALSE(area.Contains(Position{59.5f + kEps, 50.0f}, 1.5f));

        // 원+대상: 중심은 조준점이다.
        const SkillSpec atTarget{.range = 14.0f, .shape = ESkillShape::Circle, .origin = Common::ESkillOrigin::Target, .size = 6.0f};
        const auto aimed = SkillArea::For(atTarget, Position{0.0f, 0.0f}, Position{10.0f, 0.0f});
        EXPECT_TRUE(aimed.Contains(Position{16.0f, 0.0f}, 0.0f));
        EXPECT_FALSE(aimed.Contains(Position{3.0f, 0.0f}, 0.0f)) << "시전자 곁은 원 밖";
    }

    // 부채꼴 120도(반각 60), 반지름 7, +x 쪽.
    TEST(SkillAreaTest, FanBoundaryAndSlack)
    {
        const SkillSpec spec{.range = 6.0f, .shape = ESkillShape::Fan, .origin = Common::ESkillOrigin::Self, .size = 7.0f, .angleDeg = 120.0f};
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
        const SkillSpec spec{.range = 10.0f, .shape = ESkillShape::Line, .origin = Common::ESkillOrigin::Self, .size = 10.0f, .width = 3.0f};
        const auto area = SkillArea::For(spec, Position{0.0f, 0.0f}, Position{0.0f, 4.0f});
        EXPECT_TRUE(area.Contains(Position{0.0f, 0.0f}, 0.0f));
        EXPECT_TRUE(area.Contains(Position{1.5f, 10.0f}, 0.0f)) << "끝 모서리";
        EXPECT_FALSE(area.Contains(Position{1.5f + kEps, 5.0f}, 0.0f));
        EXPECT_FALSE(area.Contains(Position{0.0f, 10.0f + kEps}, 0.0f));
        EXPECT_FALSE(area.Contains(Position{0.0f, -kEps}, 0.0f)) << "시전자 뒤";
        EXPECT_TRUE(area.Contains(Position{2.0f, 10.5f}, 0.5f)) << "여유는 사방으로";
        EXPECT_TRUE(area.Contains(Position{0.0f, -0.5f}, 0.5f));
        EXPECT_FALSE(area.Contains(Position{2.0f + kEps, 5.0f}, 0.5f));
    }

    // ── 존 안의 시전·투사체 ──────────────────────────────────────────────

    // 서 있기만 하는 몬스터(과녁). 곁의 사람을 쫓아가 때리면 위치·통지가 섞인다.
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
                                                  const std::vector<byte>& payload)
            {
                if (packetId != PacketId::Z2CSkillNotify)
                {
                    return;
                }
                Common::Z2CSkillNotify notify{};
                ASSERT_TRUE(Common::FromBytes(notify, payload));
                _notifies.push_back(notify);
                _notifiedSessions.push_back(targets);
            });
        }

        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y, const ClassSpec& classSpec)
        {
            auto player = std::make_shared<Player>(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                   Common::PlayerId{id}, Common::ZoneId{1}, x, y,
                                                   std::make_shared<MailModel::RwLocked>(std::vector<Common::MailInfo>{}),
                                                   std::vector<Common::CurrencyInfo>{}, std::vector<Common::ItemInfo>{},
                                                   classSpec);
            _zone.Units().AddUnit(player);
            return player;
        }

        [[nodiscard]] std::shared_ptr<Monster> AddMonster(const int64_t id, const float x, const float y, const MonsterSpec& spec = DummySpec())
        {
            auto monster = std::make_shared<Monster>(UnitId{id}, Common::ZoneId{1}, Position{x, y}, spec);
            _zone.Units().AddUnit(monster);
            return monster;
        }

        // 격자에 편입(범위 대상 찾기는 시전자 Near 를 본다).
        void Settle() { _zone.Tick(UnitTickContext{0, 0.05f, _start, &_zone}); }

        [[nodiscard]] static int32_t HpOf(const Unit& unit) { return unit.Get<CombatComponent>()->GetHp(); }
        [[nodiscard]] static bool IsCasting(const Unit& unit) { return unit.Get<CombatComponent>()->GetStateView().casting; }

        Core::SessionHolder _worldLink;
        Zone _zone{ZoneDef{Common::ZoneId{1}, 0.0f, 100.0f, 0.0f, 100.0f}, _worldLink};
        Clock::time_point _start{Clock::now()};
        std::vector<Common::Z2CSkillNotify> _notifies;
        std::vector<std::vector<Core::SessionId>> _notifiedSessions;
    };

    // 화염 폭발(원+대상, 시전 1000ms): 시전 시작을 둘레에 알리고, 끝날 때 **시전 시작 때의 조준점** 둘레를 판정한다.
    TEST_F(SkillZoneTest, CastStartsWithANoticeAndLandsWhenItEnds)
    {
        const auto& flame = TestSupport::CsvSkill(SkillId{5});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto watcher = AddPlayer(2, 40.0f, 50.0f, TestSupport::kTestClassSpec);
        const auto target = AddMonster(100, 60.0f, 50.0f);
        const auto beside = AddMonster(101, 64.0f, 52.0f);    // 조준점에서 4.5: 원(6) 안
        const auto outside = AddMonster(102, 70.0f, 50.0f);   // 10: 원 밖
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

        EXPECT_EQ(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{4}), _start + 10ms).error(),
                  EAttackReject::Casting) << "시전 중엔 다른 기술도 못 쓴다";

        _zone.Combat().Resolve(_start + 999ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "시전이 끝나기 전엔 판정하지 않는다";

        target->Get<MoveComponent>().WLock()->Teleport(80.0f, 50.0f);   // 시전 중 대상이 원 밖으로 피했다
        _zone.Combat().Resolve(_start + 1000ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "피한 대상은 맞지 않는다(조준점은 시전 시작 때)";
        EXPECT_EQ(HpOf(*beside), kMonsterSpec.maxHp - flame.damage);
        EXPECT_EQ(HpOf(*outside), kMonsterSpec.maxHp);
        EXPECT_FALSE(IsCasting(*mage));
        EXPECT_EQ(_zone.Combat().GetCastingCount(), 0u);

        EXPECT_EQ(_zone.Combat().RequestSkill(*mage, beside->GetUnitId(), flame, _start + 1100ms).error(), EAttackReject::Cooldown)
            << "쿨다운은 시전 시작 때부터";
        EXPECT_TRUE(_zone.Combat().RequestSkill(*mage, beside->GetUnitId(), flame, _start + 6000ms));
    }

    // 시전 중 움직이면(kCastMoveTolerance 넘게) 취소: 취소를 알리고 판정하지 않는다. 쿨다운은 돌려주지 않는다.
    TEST_F(SkillZoneTest, MovingCancelsTheCast)
    {
        const auto& thrust = TestSupport::CsvSkill(SkillId{3});   // 직선, 시전 500ms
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
        EXPECT_EQ(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), thrust, _start + 700ms).error(), EAttackReject::Cooldown);
        EXPECT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), TestSupport::CsvSkill(SkillId{1}), _start + 700ms))
            << "취소 뒤엔 다른 기술을 쓸 수 있다";

        const auto stats = _zone.Combat().TakeCastStats();
        EXPECT_EQ(stats.started, 1u);
        EXPECT_EQ(stats.canceled, 1u);
        EXPECT_EQ(stats.fired, 0u);
    }

    // 시전자가 쓰러지면 취소.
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

    // 직선(번개 창): 시전 끝에 직선 안 대상을 시전자에서 가까운 것부터 max_targets 까지, 몬스터만 맞힌다.
    TEST_F(SkillZoneTest, LineHitsMonstersAlongItUpToMaxTargets)
    {
        auto lance = TestSupport::CsvSkill(SkillId{6});
        lance.maxTargets = 2;
        ClassSpec mageSpec = TestSupport::CsvClass(Common::ECharacterClass::Mage);
        mageSpec.skills[2] = lance;
        const auto mage = AddPlayer(1, 30.0f, 50.0f, mageSpec);
        const auto ally = AddPlayer(2, 34.0f, 50.0f, TestSupport::kTestClassSpec);   // 직선 위의 다른 플레이어
        const auto first = AddMonster(100, 36.0f, 50.0f);
        const auto second = AddMonster(101, 40.0f, 51.0f);
        const auto third = AddMonster(102, 44.0f, 50.0f);    // 셋째라 max_targets(2) 밖
        const auto aside = AddMonster(103, 38.0f, 54.0f);    // 직선 폭(2.5) 밖
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, third->GetUnitId(), lance, _start));
        _zone.Combat().Resolve(_start + 600ms);
        EXPECT_EQ(HpOf(*first), kMonsterSpec.maxHp - lance.damage);
        EXPECT_EQ(HpOf(*second), kMonsterSpec.maxHp - lance.damage);
        EXPECT_EQ(HpOf(*third), kMonsterSpec.maxHp) << "가까운 둘까지만";
        EXPECT_EQ(HpOf(*aside), kMonsterSpec.maxHp);
        EXPECT_EQ(HpOf(*ally), TestSupport::kTestClassSpec.maxHp) << "플레이어 기술은 플레이어를 맞히지 않는다";
    }

    // 마력탄(투사체, 초당 40): 출발을 알리고 거리 / 속도 뒤에 판정한다. 날아가는 중 쏜 사람이 쓰러져도 닿는다.
    TEST_F(SkillZoneTest, ProjectileLaunchesThenHitsAfterItsFlightTime)
    {
        const auto& bolt = TestSupport::CsvSkill(SkillId{4});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 70.0f, 50.0f);   // 20 -> 500ms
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

    // 보스 광역(boss_slam, 시전 1000ms, 쿨다운 6000ms -- 사용자 결정 #7·#10): 광폭화한 보스가 시전을 시작하고, 시전 중엔 서서 기다리고,
    // 끝날 때 둘레 사람을 맞힌다. 쿨다운 동안은 다시 시전하지 않고 평소 공격을 한다.
    TEST_F(SkillZoneTest, BossCastsTheSlamThenBitesWhileItCoolsDown)
    {
        MonsterSpec boss = kMonsterSpec;
        boss.ai = EMonsterAi::Boss;
        boss.areaSkill = TestSupport::CsvSkill(SkillId{20});
        const auto player = AddPlayer(1, 53.0f, 50.0f, TestSupport::kTestClassSpec);   // 3: 광역(8)·근거리(5) 안
        const auto monster = AddMonster(100, 50.0f, 50.0f, boss);
        Settle();
        (void)monster->Get<CombatComponent>().WLock()->TakeDamage(boss.maxHp / 2 + 1, _start);

        const auto tick = [&](const std::chrono::milliseconds at) { _zone.Tick(UnitTickContext{0, 0.05f, _start + at, &_zone}); };
        tick(50ms);
        ASSERT_EQ(_notifies.size(), 1u);
        EXPECT_EQ(_notifies.front().phase, ESkillPhase::CastStart);
        EXPECT_EQ(_notifies.front().target, UnitId{}) << "자기 둘레 원은 대상이 없다";
        EXPECT_EQ(_notifies.front().skill, SkillId{20});
        EXPECT_EQ(HpOf(*player), TestSupport::kTestClassSpec.maxHp) << "시전 중엔 아직";

        for (auto at = 100ms; at <= 1050ms; at += 50ms)   // 시작 틱(50ms) + 1000ms 에 끝난다
        {
            tick(at);
            EXPECT_FLOAT_EQ(monster->GetPosition().x, 50.0f) << "시전 중엔 움직이지 않는다";
        }
        EXPECT_EQ(HpOf(*player), TestSupport::kTestClassSpec.maxHp - boss.areaSkill.damage) << "시전이 끝난 틱에 맞는다";

        for (auto at = 1100ms; at < 3000ms; at += 50ms)
        {
            tick(at);
        }
        EXPECT_EQ(std::ranges::count(_notifies, ESkillPhase::CastStart, &Common::Z2CSkillNotify::phase), 1)
            << "쿨다운 중엔 다시 시전하지 않는다";
        EXPECT_LT(HpOf(*player), TestSupport::kTestClassSpec.maxHp - boss.areaSkill.damage) << "그사이 평소 공격";
    }
}
