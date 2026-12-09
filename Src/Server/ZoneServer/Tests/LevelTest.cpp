#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "Player/LevelModel.h"
#include "Unit/CombatComponent.h"
#include "TestClasses.h"
#include "TestUnitOfWork.h"

#include "Server/Core/Src/Base/CoreException.h"

// 처치 -> 지급 -> World·클라이언트 흐름은 ZoneFlowLevelTest 가 제품 처리기로 본다. 자세히: Docs/levels.html
namespace
{
    using Common::LevelInfo;
    using TestSupport::CountTasks;
    using TestSupport::RecordingUnitOfWork;

    constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n";
    constexpr std::string_view kMonsters = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n";
    constexpr std::string_view kNoSpawns = "zone,monster,count\n";
    constexpr std::string_view kHeader = "level,exp_to_next,hp_pct,attack_pct\n";

    class LevelTableTest : public ::testing::Test
    {
    protected:
        void TearDown() override { GameData::Unload(); }

        static void Load(const std::string_view levelsCsv, const std::string_view monstersCsv = kMonsters)
        {
            GameData::LoadFromText(kZones, monstersCsv, kNoSpawns, TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv, levelsCsv);
        }

        static void ExpectThrow(const std::string& rows, const std::string_view expected)
        {
            try
            {
                Load(std::string(kHeader) + rows);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
            EXPECT_FALSE(GameData::IsLoaded()) << expected;
        }
    };

    TEST_F(LevelTableTest, ReadsEveryLevelInOrder)
    {
        Load(std::string(kHeader) + "1,100,100,100\n2,200,110,105\n3,0,130,120\n");

        const auto all = GetGameData().GetAll<LevelSpec>();
        ASSERT_EQ(all.size(), 3u);
        EXPECT_EQ(all[0].level, 1);
        EXPECT_EQ(all[1].expToNext, 200);
        EXPECT_TRUE(all[2].IsMax());
        const auto* const second = GetGameData().Get<LevelSpec>(2);
        ASSERT_NE(second, nullptr);
        EXPECT_EQ(second->hpPct, 110);
        EXPECT_EQ(second->attackPct, 105);
        EXPECT_EQ(GetGameData().Get<LevelSpec>(4), nullptr);
        EXPECT_EQ(GetGameData().Get<LevelSpec>(0), nullptr);
    }

    // 레벨을 보지 않는 테스트의 기본 표: 레벨 1 하나가 곧 최대.
    TEST_F(LevelTableTest, DefaultTextTableIsASingleMaxLevel)
    {
        GameData::LoadFromText(kZones, kMonsters, kNoSpawns, TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
        ASSERT_EQ(GetGameData().GetAll<LevelSpec>().size(), 1u);
        EXPECT_TRUE(GetGameData().GetAll<LevelSpec>()[0].IsMax());
    }

    TEST_F(LevelTableTest, BrokenRowsThrowWithTheFileAndLine)
    {
        ExpectThrow("1,100,100,100\n1,0,110,105\n", "levels.csv:3");                    // 겹침
        ExpectThrow("1,100,100,100\n1,0,110,105\n", "겹친다");
        ExpectThrow("1,100,100,100\n3,0,110,105\n", "빈 칸 없이");                       // 2 를 건너뜀
        ExpectThrow("2,0,100,100\n", "빈 칸 없이");                                       // 1 부터가 아님
        ExpectThrow("1,100,110,100\n2,0,120,105\n", "레벨 1 의 hp_pct");                  // 레벨 1 은 100/100
        ExpectThrow("1,0,100,100\n2,0,110,105\n", "뒤에 줄이 더 있다");                   // 중간의 0
        ExpectThrow("1,100,100,100\n2,200,110,105\n", "마지막 줄(레벨 2)");               // 최대 레벨 없음
        ExpectThrow("1,-1,100,100\n", "levels.csv:2");                                    // 범위
        ExpectThrow("1,100,100,100\n2,0,0,105\n", "levels.csv:3");                        // 백분율 0
        ExpectThrow("", "레벨이 하나도 없다");
    }

    // exp 열이 없는 옛 표·테스트 표는 0 이다.
    TEST_F(LevelTableTest, MonsterExpColumnIsOptional)
    {
        Load(GameData::kFlatLevelsCsv,
             "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,exp\n1,40,20,8,25,4,1200,4,3,,17\n");
        ASSERT_NE(GetGameData().Get<MonsterSpec>(Common::MonsterTemplateId{1}), nullptr);
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(Common::MonsterTemplateId{1})->exp, 17);
        GameData::Unload();

        Load(GameData::kFlatLevelsCsv);
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(Common::MonsterTemplateId{1})->exp, 0) << "열이 없으면 0";
        GameData::Unload();

        try
        {
            Load(GameData::kFlatLevelsCsv,
                 "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,exp\n1,40,20,8,25,4,1200,4,3,,-3\n");
            ADD_FAILURE() << "음수 exp 를 받았다";
        }
        catch (const Core::CoreException& ex)
        {
            EXPECT_NE(std::string_view(ex.what()).find("monsters.csv:2"), std::string_view::npos) << ex.what();
        }
    }

    // ── LevelModel ──────────────────────────────────────────────────────────

    // 테스트 표: 1 -> 2 에 100.
    TEST(LevelModelTest, LevelsUpExactlyAtTheBoundaryAndKeepsTheRest)
    {
        auto model = TestSupport::TestLevel();
        RecordingUnitOfWork first;
        EXPECT_EQ(model.AddExp(99, first), 0);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 1, .exp = 99}));
        ASSERT_EQ(CountTasks(first, Common::ETaskType::LevelUpdate), 1u);
        const auto& task = static_cast<const Common::LevelUpdateTask&>(*first.GetTasks().front());
        EXPECT_EQ(task.Value().New(), (LevelInfo{.level = 1, .exp = 99}));
        EXPECT_EQ(task.Value().Prev(), Common::kStartLevel);

        RecordingUnitOfWork second;
        EXPECT_EQ(model.AddExp(1, second), 1) << "딱 채우면 오른다";
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 2, .exp = 0}));

        RecordingUnitOfWork third;
        EXPECT_EQ(model.AddExp(250, third), 1);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 3, .exp = 50})) << "2 -> 3 에 200, 넘친 50 이 남는다";
        EXPECT_EQ(model.Spec().hpPct, 120);
    }

    TEST(LevelModelTest, OneGrantCanCrossSeveralLevels)
    {
        auto model = TestSupport::TestLevel();
        RecordingUnitOfWork unitOfWork;
        EXPECT_EQ(model.AddExp(100 + 200 + 350 + 7, unitOfWork), 3);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 4, .exp = 7}));
        EXPECT_EQ(CountTasks(unitOfWork, Common::ETaskType::LevelUpdate), 1u) << "여러 레벨이어도 태스크는 하나(최종 값)";
    }

    TEST(LevelModelTest, StopsAtTheMaxLevelWithZeroExp)
    {
        auto model = TestSupport::TestLevel(LevelInfo{.level = 9, .exp = 2500});
        RecordingUnitOfWork reach;
        EXPECT_EQ(model.AddExp(5000, reach), 1);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 10, .exp = 0})) << "넘친 경험치는 버린다";
        EXPECT_TRUE(model.IsMaxLevel());

        RecordingUnitOfWork after;
        EXPECT_EQ(model.AddExp(100, after), 0);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 10, .exp = 0}));
        EXPECT_TRUE(after.GetTasks().empty());
    }

    TEST(LevelModelTest, NegativeIsRejectedAndZeroChangesNothing)
    {
        auto model = TestSupport::TestLevel(LevelInfo{.level = 2, .exp = 10});
        RecordingUnitOfWork unitOfWork;
        const auto negative = model.AddExp(-1, unitOfWork);
        ASSERT_FALSE(negative);
        EXPECT_EQ(negative.error(), EErrorCode::InvalidExpAmount);
        EXPECT_EQ(model.AddExp(0, unitOfWork), 0);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 2, .exp = 10}));
        EXPECT_TRUE(unitOfWork.GetTasks().empty());
    }

    // 표를 줄여 저장된 레벨이 표보다 높은 경우.
    TEST(LevelModelTest, LevelAboveTheTableUsesTheLastRowAndCollectsNoMore)
    {
        auto model = TestSupport::TestLevel(LevelInfo{.level = 30, .exp = 5});
        EXPECT_EQ(model.Spec().level, 10);
        EXPECT_TRUE(model.IsMaxLevel());
        RecordingUnitOfWork unitOfWork;
        EXPECT_EQ(model.AddExp(100, unitOfWork), 0);
        EXPECT_EQ(model.Get(), (LevelInfo{.level = 30, .exp = 5})) << "값을 고치면 World 캐시와 갈린다";

        const LevelModel empty{Common::kStartLevel, std::span<const LevelSpec>{}};
        EXPECT_EQ(empty.Spec().hpPct, 100);
        EXPECT_TRUE(empty.IsMaxLevel());
    }

    TEST(LevelModelTest, ScaleRoundsDownAndKeepsAtLeastOneHp)
    {
        constexpr LevelSpec kSpec{.level = 3, .expToNext = 1, .hpPct = 120, .attackPct = 105};
        EXPECT_EQ(kSpec.ScaleHp(150), 180);
        EXPECT_EQ(kSpec.ScaleHp(90), 108);
        EXPECT_EQ(kSpec.ScaleDamage(20), 21);
        EXPECT_EQ(kSpec.ScaleDamage(15), 15) << "15 x 1.05 = 15.75 -> 15(버림)";
        EXPECT_EQ(kSpec.ScaleDamage(0), 0);
        constexpr LevelSpec kTiny{.level = 2, .expToNext = 1, .hpPct = 1, .attackPct = 1};
        EXPECT_EQ(kTiny.ScaleHp(50), 1);
    }

    // ── 전투 칸 ─────────────────────────────────────────────────────────────

    // 네 번째 인자: true = 레벨 업(가득 채움), false = 되돌리기(넘친 HP·MP 만 깎음).
    TEST(LevelCombatTest, ApplyLevelHealsTheLivingAndLeavesTheDeadAtZero)
    {
        using Clock = CombatComponent::Clock;
        CombatComponent combat(150, std::chrono::milliseconds{1000}, false, uint8_t{1}, 20);
        const auto now = Clock::now();
        (void)combat.TakeDamage(60, now);
        EXPECT_EQ(combat.GetAppearView().level, 1);

        const auto up = combat.ApplyLevel(2, 165, 22, true);
        EXPECT_EQ(up.hp.hp, 165);
        EXPECT_EQ(up.hp.maxHp, 165);
        EXPECT_EQ(up.mp.mp, 22);
        EXPECT_EQ(up.mp.maxMp, 22);
        EXPECT_EQ(combat.GetAppearView().level, 2);

        const auto back = combat.ApplyLevel(1, 150, 20, false);
        EXPECT_EQ(back.hp.hp, 150) << "되돌리기는 넘친 만큼만 깎는다";
        EXPECT_EQ(back.mp.mp, 20);
        (void)combat.TakeDamage(40, now);
        EXPECT_EQ(combat.ApplyLevel(1, 150, 20, false).hp.hp, 110) << "줄일 것이 없으면 그대로";

        (void)combat.TakeDamage(100'000, now);
        ASSERT_TRUE(combat.IsDead());
        const auto dead = combat.ApplyLevel(3, 180, 24, true);
        EXPECT_EQ(dead.hp.hp, 0) << "쓰러진 채 레벨이 올라도 0";
        EXPECT_EQ(dead.hp.maxHp, 180);
        const auto revived = combat.TryAutoRevive(now + std::chrono::seconds{2});
        ASSERT_TRUE(revived);
        EXPECT_EQ(revived->hp.hp, 180) << "부활은 새 최대 HP 로";
        EXPECT_EQ(revived->mp.mp, 24) << "MP 도 새 최대로";
    }
}
