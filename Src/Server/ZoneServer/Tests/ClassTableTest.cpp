#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "TestClasses.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace
{
    using Common::ECharacterClass;

    constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n";
    constexpr std::string_view kMonsters = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,None\n";
    constexpr std::string_view kNoSpawns = "zone,monster,count\n";
    constexpr std::string_view kHeader = "id,key,name,model,hp,move_speed,skills\n";

    class ClassTableTest : public ::testing::Test
    {
    protected:
        void TearDown() override { GameData::Unload(); }

        static void Load(const std::string_view classesCsv)
        {
            GameData::LoadFromText(kZones, kMonsters, kNoSpawns, classesCsv, TestSupport::kTestSkillsCsv);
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

    // 줄을 id 역순으로 넣는다: 줄 순서와 상관없이 id 로 찾는지 본다.
    TEST_F(ClassTableTest, ReadsEveryClassWithItsStatsAndSkills)
    {
        Load(std::string(kHeader) + "2,mage,마법사,mage,90,27,4|5|6\n1,knight,기사,knight,150,30,1|3\n");

        ASSERT_EQ(GetGameData().GetAll<ClassSpec>().size(), 2u);
        EXPECT_EQ(GetGameData().GetAll<ClassSpec>().front().classId, ECharacterClass::Knight) << "id 순서";

        const auto* const knight = GetGameData().Get<ClassSpec>(ECharacterClass::Knight);
        ASSERT_NE(knight, nullptr);
        EXPECT_EQ(knight->maxHp, 150);
        EXPECT_FLOAT_EQ(knight->moveSpeed, 30.0f);
        ASSERT_EQ(knight->Skills().size(), 2u) << "적은 기술 수만큼";
        EXPECT_EQ(knight->BasicAttack().id, TestSupport::kMeleeSkill);
        EXPECT_FLOAT_EQ(knight->BasicAttack().range, 5.0f);
        EXPECT_EQ(knight->BasicAttack().cooldownMs, 600);
        EXPECT_EQ(knight->BasicAttack().damage, 20);
        EXPECT_EQ(knight->Skills()[1].id, Common::SkillId{3});
        EXPECT_EQ(knight->Skills()[1].shape, Common::ESkillShape::Line);
        EXPECT_EQ(knight->FindSkill(Common::SkillId{2}), nullptr) << "적지 않은 기술은 그 직업 것이 아니다";
        ASSERT_NE(knight->FindSkill(Common::SkillId{3}), nullptr);
        EXPECT_EQ(knight->FindSkill(Common::SkillId{3})->damage, 30);

        const auto* const mage = GetGameData().Get<ClassSpec>(ECharacterClass::Mage);
        ASSERT_NE(mage, nullptr);
        EXPECT_EQ(mage->maxHp, 90);
        EXPECT_FLOAT_EQ(mage->moveSpeed, 27.0f);
        ASSERT_EQ(mage->Skills().size(), 3u);
        EXPECT_EQ(mage->BasicAttack().id, TestSupport::kRangedSkill);
        EXPECT_FLOAT_EQ(mage->BasicAttack().range, 20.0f);
        EXPECT_FLOAT_EQ(mage->BasicAttack().projectileSpeed, 40.0f) << "마력탄은 투사체";
        EXPECT_EQ(mage->FindSkill(Common::SkillId{5})->castMs, 1000);
        EXPECT_EQ(mage->FindSkill(TestSupport::kMeleeSkill), nullptr);

        EXPECT_EQ(GetGameData().Get<ClassSpec>(ECharacterClass::None), nullptr);
    }

    TEST_F(ClassTableTest, RowsThatDisagreeWithTheCodeStopWithFileAndLine)
    {
        constexpr std::string_view kMage = "2,mage,마법사,mage,90,27,4\n";
        ExpectThrow("1,knight,기사,knight,150,30,1\n3,archer,궁수,mage,80,30,4\n" + std::string(kMage),
                    "classes.csv:3 id 코드에 없는 직업 id 3");
        ExpectThrow("1,mage,기사,knight,150,30,1\n" + std::string(kMage), "classes.csv:2 key id 1 의 key 는 'knight'");
        ExpectThrow(std::string(kMage), "classes.csv 직업 'knight'(id 1) 줄이 없다");
        ExpectThrow("1,knight,기사,knight,150,30,1\n" + std::string(kMage) + std::string(kMage), "classes.csv:4 id id 2 가 겹친다");
    }

    // 이동 속도 30 이하는 고스트 사거리 여유의 전제다.
    TEST_F(ClassTableTest, OutOfRangeValuesAndUnknownSkillsStopWithFileAndLine)
    {
        constexpr std::string_view kKnight = "1,knight,기사,knight,150,30,1\n";
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,31,4\n", "classes.csv:3 move_speed");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,0,27,4\n", "classes.csv:3 hp");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,27,4|5|6|7|1\n", "classes.csv:3 skills 기술은 1~4개다");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,27,4|4\n", "classes.csv:3 skills 기술 4 가 두 번 있다");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,27,4|bolt\n", "classes.csv:3 skills 기술 id 가 아니다: 'bolt'");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,27,4|99\n", "classes.csv:3 skills skills.csv 에 없는 기술 99");
    }

    // 첫 칸이 기본 공격(대상에게 쓰는 기술)이라 self 는 안 되고, 둘째 칸 이후는 된다(실제 classes.csv 의 4번 칸).
    TEST_F(ClassTableTest, SelfSkillInTheBasicAttackSlotStopsWithFileAndLine)
    {
        ExpectThrow("1,knight,기사,knight,150,30,7|1\n2,mage,마법사,mage,90,27,4\n", "classes.csv:2 skills 첫 기술(기본 공격)은 자기 효과(self)일 수 없다: 7");
        Load(std::string(kHeader) + "1,knight,기사,knight,150,30,1|7\n2,mage,마법사,mage,90,27,4|7\n");
        EXPECT_EQ(GetGameData().Get<ClassSpec>(ECharacterClass::Knight)->Skills()[1].id, TestSupport::kReflectSkill);
    }
}
