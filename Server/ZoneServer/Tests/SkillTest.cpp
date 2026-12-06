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

        SkillTable test;
        test.Load(Core::CsvFile::Parse(TestSupport::kTestSkillsCsv, "skills.csv"));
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
            EXPECT_EQ(a.effect, b.effect) << a.id.Value();
            EXPECT_EQ(a.durationMs, b.durationMs) << a.id.Value();
        }

        const auto* const slam = real.Find(SkillId{20});
        ASSERT_NE(slam, nullptr);
        EXPECT_EQ(slam->shape, ESkillShape::Circle);
        EXPECT_FALSE(slam->NeedsTarget()) << "자기 둘레 원은 대상이 없다";
        // 반사 처치(파밍, Docs/farming.html): 자기 효과, 대상 없음, 범위 아님.
        const auto* const reflect = real.Find(SkillId{7});
        ASSERT_NE(reflect, nullptr);
        EXPECT_EQ(reflect->shape, ESkillShape::Self);
        EXPECT_EQ(reflect->effect, Common::ESkillEffect::ReflectKill);
        EXPECT_GT(reflect->durationMs, 0);
        EXPECT_FALSE(reflect->NeedsTarget());
        EXPECT_FALSE(reflect->IsArea());
        EXPECT_FLOAT_EQ(reflect->Reach(), 0.0f);
        EXPECT_EQ(real.Find(SkillId{8}), nullptr);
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

    // 자기 효과(self, 반사 처치)는 effect·duration_ms 가 있어야 하고 대상·모양·피해·시전이 없다. 다른 모양은 effect 를 쓰지 않는다.
    // effect·duration_ms 열이 없는 표(옛 파일)는 전부 none·0 이다(위 BadRows 의 줄들).
    TEST(SkillTableTest, SelfEffectRowsNeedAnEffectAndADurationAndNothingElse)
    {
        constexpr std::string_view kEffectHeader =
            "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,effect,duration_ms\n";
        const auto load = [&](const std::string_view rows)
        {
            SkillTable table;
            table.Load(Core::CsvFile::Parse(std::string(kEffectHeader) + std::string(rows), "skills.csv"));
            return table;
        };
        const auto good = load("7,r,r,self,self,0,0,0,0,0,30000,0,0,1,reflect_kill,15000\n");
        ASSERT_NE(good.Find(SkillId{7}), nullptr);
        EXPECT_EQ(good.Find(SkillId{7})->effect, Common::ESkillEffect::ReflectKill);
        EXPECT_EQ(good.Find(SkillId{7})->durationMs, 15000);

        const auto expectThrow = [&](const std::string_view rows, const std::string_view expected)
        {
            try
            {
                (void)load(rows);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
        };
        expectThrow("7,r,r,self,self,0,0,0,0,0,30000,0,0,1,none,15000\n", "skills.csv:2 effect self 는 효과가 있어야 한다");
        expectThrow("7,r,r,self,self,0,0,0,0,0,30000,0,0,1,reflect_kill,0\n", "skills.csv:2 duration_ms self 는 지속 시간이 있어야 한다");
        expectThrow("7,r,r,self,target,0,0,0,0,0,30000,0,0,1,reflect_kill,15000\n", "skills.csv:2 origin self 모양은 self 다");
        expectThrow("7,r,r,self,self,5,0,0,0,0,30000,0,0,1,reflect_kill,15000\n", "skills.csv:2 range self 는 range·size·angle·width 가 0");
        expectThrow("7,r,r,self,self,0,0,0,0,0,30000,9,0,1,reflect_kill,15000\n", "skills.csv:2 damage self 는 피해가 없다");
        expectThrow("7,r,r,self,self,0,0,0,0,500,30000,0,0,1,reflect_kill,15000\n", "skills.csv:2 cast_ms self 는 시전이 없다");
        expectThrow("7,r,r,self,self,0,0,0,0,0,30000,0,0,1,shield,15000\n", "skills.csv:2 effect 모르는 효과: 'shield'");
        expectThrow("1,a,a,single,target,5,0,0,0,0,600,20,0,1,reflect_kill,0\n", "skills.csv:2 effect 효과·duration_ms 는 self 모양만");
        expectThrow("1,a,a,single,target,5,0,0,0,0,600,20,0,1,none,1000\n", "skills.csv:2 effect 효과·duration_ms 는 self 모양만");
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

    // 직선은 길이만이 아니라 끝 모서리(길이, 반폭)까지 닿는다(리뷰 R3). 폭이 큰 줄은 길이가 상한 안이어도 거절한다.
    TEST(SkillTableTest, LineReachIncludesItsHalfWidth)
    {
        const SkillSpec wide{.range = 20.0f, .cooldownMs = 600, .damage = 1, .id = SkillId{1}, .shape = ESkillShape::Line,
                             .origin = Common::ESkillOrigin::Self, .size = 20.0f, .width = 100.0f, .maxTargets = 4};
        EXPECT_NEAR(wide.Reach(), std::hypot(20.0f, 50.0f), 0.01f) << "끝 모서리까지 약 53.85";
        EXPECT_TRUE(SkillTable::Validate(wide).starts_with("range 닿는 곳")) << SkillTable::Validate(wide);

        // 실제 번개 창(18 x 2.5)은 모서리 hypot(18, 1.25) = 18.04 로 상한 안.
        EXPECT_EQ(SkillTable::Validate(TestSupport::CsvSkill(SkillId{6})), "");
        auto atCap = TestSupport::CsvSkill(SkillId{6});
        atCap.size = 20.4f;
        atCap.width = 4.0f;   // hypot(20.4, 2) = 20.50
        EXPECT_EQ(SkillTable::Validate(atCap), "");
        atCap.width = 4.4f;   // hypot(20.4, 2.2) = 20.52
        EXPECT_TRUE(SkillTable::Validate(atCap).starts_with("range 닿는 곳"));
    }

    // 한 대상 기술은 시전이 없다(리뷰 C1-03). 시전을 붙이면 끝날 때 대상을 다시 찾아 따라가게 되어 "조준은 시전 시작 때 고정"과 어긋난다.
    TEST(SkillTableTest, SingleTargetSkillHasNoCast)
    {
        const SkillSpec single{.range = 5.0f, .cooldownMs = 600, .damage = 1, .id = SkillId{1}, .castMs = 500, .maxTargets = 1};
        EXPECT_TRUE(SkillTable::Validate(single).starts_with("cast_ms")) << SkillTable::Validate(single);
        auto projectile = single;
        projectile.projectileSpeed = 40.0f;
        EXPECT_TRUE(SkillTable::Validate(projectile).starts_with("cast_ms"));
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
        EXPECT_TRUE(area.Contains(Position{2.0f, 10.0f}, 0.5f)) << "여유는 사방으로";
        EXPECT_TRUE(area.Contains(Position{0.0f, 10.5f}, 0.5f));
        EXPECT_TRUE(area.Contains(Position{0.0f, -0.5f}, 0.5f));
        EXPECT_FALSE(area.Contains(Position{2.0f + kEps, 5.0f}, 0.5f));

        // 모서리는 둥글다(모서리에서 여유 안) -- 그래야 여유를 준 모양 전체가 시전자에서 Reach() + 여유 안이다(리뷰 R3).
        EXPECT_TRUE(area.Contains(Position{1.5f + 0.35f, 10.0f + 0.35f}, 0.5f)) << "모서리에서 0.49";
        EXPECT_FALSE(area.Contains(Position{2.0f, 10.5f}, 0.5f)) << "모서리에서 0.71";
    }

    // 여유를 준 모양 안의 어느 점도 시전자에서 Reach() + 여유를 넘지 않는다 -- 범위 대상 찾기를 시전자 Near 로 끝내는 전제(리뷰 R1·R3).
    // 원+대상은 조준점이 사거리(range) 안이어야 성립하므로 For 가 조준점을 사거리 안으로 당긴다.
    TEST(SkillAreaTest, EverythingInsideTheSlackedShapeIsWithinReachPlusSlack)
    {
        constexpr float kSlack = Common::kClientLagSlack + Common::kGhostRangeSlack;
        const Position caster{0.0f, 0.0f};
        for (const auto id : {2, 3, 5, 6, 20})
        {
            const auto& spec = TestSupport::CsvSkill(SkillId{static_cast<uint8_t>(id)});
            // 조준점은 사거리 + 지연 여유 끝(FindAim 이 받아 주는 가장 먼 곳).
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
                if (_onSkillNotify)
                {
                    _onSkillNotify(notify);
                }
            });
        }

        [[nodiscard]] std::shared_ptr<Player> AddPlayer(const int64_t id, const float x, const float y, const ClassSpec& classSpec)
        {
            auto player = std::make_shared<Player>(_worldLink, Core::SessionId{static_cast<uint64_t>(id)},
                                                   Common::PlayerId{id}, Common::ZoneId{1}, x, y,
                                                   std::make_shared<MailModel::RwLocked>(std::vector<Common::MailInfo>{}),
                                                   std::vector<Common::CurrencyInfo>{}, std::vector<Common::ItemInfo>{},
                                                   classSpec, TestSupport::TestLevel());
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
        std::function<void(const Common::Z2CSkillNotify&)> _onSkillNotify;   // 통지가 팬아웃되는 그 순간에 본다(큐 상태 확인)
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

    // 시전 시작 통지는 시전이 큐에 들어가기 **전에** 나간다(리뷰 C1-01). 큐에 먼저 넣으면, 통지를 보내기 전 그 틈에 TICK 레인의
    // Resolve 가 시전을 꺼내 취소할 수 있어 BROADCAST 레인에 CastCancel 이 CastStart 보다 먼저 쌓인다. 통지가 팬아웃되는 순간
    // 큐가 비어 있으면 그 틈이 없다(시전은 큐에 들어가기 전엔 취소될 수 없다). 투사체 출발(Launch)과 적중 큐도 같다.
    TEST_F(SkillZoneTest, StartAndLaunchNoticesGoOutBeforeTheQueueCanSeeThem)
    {
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        Settle();

        std::vector<std::pair<ESkillPhase, size_t>> queuedAtNotice;
        _onSkillNotify = [&](const Common::Z2CSkillNotify& notify)
        {
            queuedAtNotice.emplace_back(notify.phase, notify.phase == ESkillPhase::CastStart ? _zone.Combat().GetCastingCount()
                                                                                              : _zone.Combat().GetPendingCount());
        };

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{5}), _start));
        _zone.Combat().Resolve(_start + 1000ms);
        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{4}), _start + 2000ms));

        ASSERT_EQ(queuedAtNotice.size(), 2u);
        EXPECT_EQ(queuedAtNotice[0], std::pair(ESkillPhase::CastStart, size_t{0})) << "시전 시작 통지 때 시전 큐에 벌써 있으면 취소가 앞지를 수 있다";
        EXPECT_EQ(queuedAtNotice[1], std::pair(ESkillPhase::Launch, size_t{0})) << "출발 통지 때 적중 큐에 벌써 있으면 결과가 앞지를 수 있다";
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 1u) << "통지 뒤엔 큐에 들어갔다";
    }

    // 시전 없는 범위 기술은 맞힐 대상이 없어도 쓰는 순간 쿨다운을 쓴다(시전 기술과 같은 규칙 -- 리뷰 C1-03 확인).
    TEST_F(SkillZoneTest, InstantAreaSkillUsesItsCooldownEvenWithNobodyAround)
    {
        auto instant = TestSupport::CsvSkill(SkillId{20});   // 자기 둘레 원 8
        instant.castMs = 0;
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto distant = AddMonster(100, 70.0f, 50.0f);   // 20: 원 밖
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, UnitId{}, instant, _start)) << "빈 곳에 써도 거절하지 않는다";
        _zone.Combat().Resolve(_start + 50ms);
        EXPECT_EQ(HpOf(*distant), kMonsterSpec.maxHp);
        EXPECT_EQ(_zone.Combat().RequestSkill(*mage, UnitId{}, instant, _start + 100ms).error(), EAttackReject::Cooldown);
        EXPECT_TRUE(_notifies.empty()) << "시전이 없으니 시전 통지도 없다";
    }

    // 존 이동 중인 시전자의 시전은 취소하고 시전 중 표시를 푼다(리뷰 C1-04). 존 이동이 되돌아와 같은 Player 객체가 남아도
    // 다른 기술이 Casting 으로 막히지 않는다.
    TEST_F(SkillZoneTest, ZoneCrossingCancelsTheCastAndClearsTheCastingMark)
    {
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{5}), _start));
        ASSERT_TRUE(mage->TryBeginZoneCrossing());
        _zone.Combat().Resolve(_start + 100ms);
        EXPECT_FALSE(IsCasting(*mage));
        ASSERT_EQ(_notifies.size(), 2u);
        EXPECT_EQ(_notifies.back().phase, ESkillPhase::CastCancel);
        EXPECT_EQ(_zone.Combat().GetCastingCount(), 0u);

        mage->EndZoneCrossing();   // 존 이동이 되돌아왔다(같은 객체)
        _zone.Combat().Resolve(_start + 1000ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "취소된 시전은 판정하지 않는다";
        EXPECT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{4}), _start + 1100ms))
            << "시전 중 표시가 풀려 다른 기술을 쓸 수 있다";
        const auto stats = _zone.Combat().TakeCastStats();
        EXPECT_EQ(stats.canceled, 1u);
        EXPECT_EQ(stats.fired, 0u);
    }

    // 컨테이너에서 빠진 시전자(접속 종료·존 이동 완료)의 시전은 판정 없이 버린다. 둘레가 없어 취소 통지도 없다(리뷰 C1-04).
    TEST_F(SkillZoneTest, CasterWhoLeftTheZoneHasTheCastDroppedSilently)
    {
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{5}), _start));
        ASSERT_TRUE(_zone.Units().RemoveUnit(mage->GetUnitId()));
        _zone.Combat().Resolve(_start + 1000ms);
        EXPECT_EQ(_zone.Combat().GetCastingCount(), 0u);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp);
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u);
        ASSERT_EQ(_notifies.size(), 1u) << "시작 통지만";
        const auto stats = _zone.Combat().TakeCastStats();
        EXPECT_EQ(stats.canceled, 1u);
        EXPECT_EQ(stats.fired, 0u);
    }

    // 시전 중 같은 id 의 다른 객체로 바뀌면(나갔다가 같은 id 로 다시 들어옴) 이전 시전은 새 객체로 이어지지 않는다(리뷰 R2).
    TEST_F(SkillZoneTest, CastDoesNotCarryOverToANewObjectWithTheSameId)
    {
        const auto& flame = TestSupport::CsvSkill(SkillId{5});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), flame, _start));
        ASSERT_TRUE(_zone.Units().RemoveUnit(mage->GetUnitId()));
        [[maybe_unused]] const auto again = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        Settle();

        _zone.Combat().Resolve(_start + 1000ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp) << "이전 연결의 시전이 새 객체로 터지면 안 된다";
        EXPECT_EQ(_zone.Combat().GetPendingCount(), 0u);
        const auto stats = _zone.Combat().TakeCastStats();
        EXPECT_EQ(stats.canceled, 1u);
        EXPECT_EQ(stats.fired, 0u);
    }

    // 새 객체가 같은 기술을 시전하는 중이면, 이전 시전을 버릴 때 새 시전의 "시전 중" 표시를 건드리지 않는다(리뷰 R2).
    TEST_F(SkillZoneTest, OldCastDoesNotEndTheNewObjectsCastOfTheSameSkill)
    {
        const auto& flame = TestSupport::CsvSkill(SkillId{5});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), flame, _start));
        ASSERT_TRUE(_zone.Units().RemoveUnit(mage->GetUnitId()));
        const auto again = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        Settle();
        ASSERT_TRUE(_zone.Combat().RequestSkill(*again, target->GetUnitId(), flame, _start + 500ms));

        _zone.Combat().Resolve(_start + 1000ms);   // 이전 시전의 끝 시각, 새 시전은 1500ms 까지
        EXPECT_TRUE(IsCasting(*again)) << "이전 시전의 끝이 새 시전을 풀면 안 된다";
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp);

        _zone.Combat().Resolve(_start + 1500ms);
        EXPECT_FALSE(IsCasting(*again));
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - flame.damage) << "새 시전은 한 번 맞는다";
    }
    // 한 대상 기술에 cast_ms 가 있어도(SkillTable::Validate 를 거치지 않은 SkillSpec) 시전 중 표시가 영영 남지 않는다(리뷰 C1-03).
    // 한 대상 기술은 시전 길이 없어 아무도 EndCast 하지 않으므로, 시전 중 표시는 범위 기술만 켠다.
    TEST_F(SkillZoneTest, SingleTargetSkillWithCastMsNeverLeavesTheCasterCasting)
    {
        const SkillSpec castSingle{.range = 5.0f, .cooldownMs = 600, .damage = 1, .id = SkillId{1}, .castMs = 500, .maxTargets = 1};
        const auto knight = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 53.0f, 50.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), castSingle, _start));
        EXPECT_FALSE(IsCasting(*knight));
        _zone.Combat().Resolve(_start + 1000ms);
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - castSingle.damage) << "한 대상 판정은 그대로 바로 나간다";
        EXPECT_TRUE(_zone.Combat().RequestSkill(*knight, target->GetUnitId(), TestSupport::CsvSkill(SkillId{2}), _start + 2000ms))
            << "다른 기술이 Casting 으로 막히면 안 된다";
    }

    // Resolve 의 시전 처리 중 예외가 나도(통지·대상 찾기의 할당) 이미 쏜 시전을 다음 틱에 다시 쏘지 않는다(리뷰 C1-04).
    // 시전 큐 [화염 폭발(쏨), 관통 찌르기(움직여 취소 -- 그 통지에서 던짐)].
    TEST_F(SkillZoneTest, ExceptionWhileResolvingCastsDoesNotFireACastTwice)
    {
        const auto& flame = TestSupport::CsvSkill(SkillId{5});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto knight = AddPlayer(2, 50.0f, 60.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        const auto knightTarget = AddMonster(101, 55.0f, 60.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), flame, _start));
        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, knightTarget->GetUnitId(), TestSupport::CsvSkill(SkillId{3}), _start + 600ms));
        knight->Get<MoveComponent>().WLock()->Teleport(50.0f, 60.0f + Common::kCastMoveTolerance + 1.0f);

        bool thrown = false;
        _onSkillNotify = [&](const Common::Z2CSkillNotify& notify)
        {
            if (notify.phase == ESkillPhase::CastCancel && !thrown)
            {
                thrown = true;
                throw std::bad_alloc{};
            }
        };
        EXPECT_THROW(_zone.Combat().Resolve(_start + 1000ms), std::bad_alloc);
        ASSERT_TRUE(thrown);

        for (auto at = 1050ms; at <= 1200ms; at += 50ms)
        {
            _zone.Combat().Resolve(_start + at);
        }
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - flame.damage) << "쏜 시전이 남아 다시 쏘면 두 번 맞는다";
        EXPECT_FALSE(IsCasting(*mage)) << "다른 시전자의 시전 중 표시도 남지 않는다(리뷰 C1-03)";
        EXPECT_FALSE(IsCasting(*knight));
    }

    // 시전 처리 중 예외가 나도 아직 끝나지 않은 시전(예외 앞에서 "아직 시전 중"이던 것, 예외 뒤라 처리하지 못한 것)은 사라지지 않고
    // 제때 쏜다 -- 버리면 그 시전자의 시전 중 표시를 풀 곳이 없어 영영 Casting 으로 거절된다(리뷰 C1-01·R1).
    // 시전 큐 [화염 폭발 A(아직 시전 중), 관통 찌르기 B(움직여 취소 -- 그 통지에서 던짐), 화염 폭발 C(처리 전)].
    TEST_F(SkillZoneTest, ExceptionWhileResolvingCastsKeepsTheUnfinishedCasts)
    {
        const auto& flame = TestSupport::CsvSkill(SkillId{5});
        const auto mage = AddPlayer(1, 50.0f, 50.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto knight = AddPlayer(2, 50.0f, 60.0f, TestSupport::CsvClass(Common::ECharacterClass::Knight));
        const auto mage2 = AddPlayer(3, 55.0f, 40.0f, TestSupport::CsvClass(Common::ECharacterClass::Mage));
        const auto target = AddMonster(100, 60.0f, 50.0f);
        const auto knightTarget = AddMonster(101, 55.0f, 60.0f);
        const auto target2 = AddMonster(102, 55.0f, 30.0f);
        Settle();

        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), flame, _start));
        ASSERT_TRUE(_zone.Combat().RequestSkill(*knight, knightTarget->GetUnitId(), TestSupport::CsvSkill(SkillId{3}), _start));
        ASSERT_TRUE(_zone.Combat().RequestSkill(*mage2, target2->GetUnitId(), flame, _start + 200ms));
        knight->Get<MoveComponent>().WLock()->Teleport(50.0f, 60.0f + Common::kCastMoveTolerance + 1.0f);

        bool thrown = false;
        _onSkillNotify = [&](const Common::Z2CSkillNotify& notify)
        {
            if (notify.phase == ESkillPhase::CastCancel && !thrown)
            {
                thrown = true;
                throw std::bad_alloc{};
            }
        };
        EXPECT_THROW(_zone.Combat().Resolve(_start + 300ms), std::bad_alloc);
        ASSERT_TRUE(thrown);
        EXPECT_FALSE(IsCasting(*knight));

        for (auto at = 350ms; at <= 1300ms; at += 50ms)
        {
            _zone.Combat().Resolve(_start + at);
        }
        EXPECT_EQ(HpOf(*target), kMonsterSpec.maxHp - flame.damage) << "예외 앞의 아직 시전 중이던 시전은 제때 한 번 쏜다";
        EXPECT_EQ(HpOf(*target2), kMonsterSpec.maxHp - flame.damage) << "예외 뒤의 처리 못 한 시전도 제때 한 번 쏜다";
        EXPECT_FALSE(IsCasting(*mage));
        EXPECT_FALSE(IsCasting(*mage2));
        EXPECT_FALSE(IsCasting(*knight));
        EXPECT_TRUE(_zone.Combat().RequestSkill(*mage, target->GetUnitId(), TestSupport::CsvSkill(SkillId{4}), _start + 2000ms))
            << "남은 시전자가 다시 기술을 쓸 수 있어야 한다";
        EXPECT_TRUE(_zone.Combat().RequestSkill(*mage2, target2->GetUnitId(), TestSupport::CsvSkill(SkillId{4}), _start + 2000ms));
    }
}
