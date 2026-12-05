#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "TestClasses.h"

#include "Server/Core/Src/Base/CoreException.h"

// 직업 표(classes.csv). GameData 를 문자열 표로 읽고 GetGameData().Get<ClassSpec>(직업) 으로 꺼낸다.
// 틀린 줄은 파일:줄과 함께 던지고 전역은 비어 있다(기동을 멈춘다).
namespace
{
    using Common::ECharacterClass;

    constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n";
    constexpr std::string_view kMonsters = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,None\n";
    constexpr std::string_view kNoSpawns = "zone,monster,count\n";
    constexpr std::string_view kHeader = "id,key,name,model,hp,move_speed,attack,attack_range,attack_cooldown_ms,attack_damage\n";

    class ClassTableTest : public ::testing::Test
    {
    protected:
        void TearDown() override { GameData::Unload(); }

        static void Load(const std::string_view classesCsv)
        {
            GameData::LoadFromText(kZones, kMonsters, kNoSpawns, classesCsv);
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

    // 서버가 쓰는 열을 읽고, 클라이언트만 쓰는 열(name·model)은 무시한다. 줄 순서와 상관없이 id 로 찾는다.
    TEST_F(ClassTableTest, ReadsEveryClassWithItsStatsAndBasicAttack)
    {
        Load(std::string(kHeader) + "2,mage,마법사,mage,90,27,ranged,20,1000,15\n1,knight,기사,knight,150,30,melee,5,600,20\n");

        ASSERT_EQ(GetGameData().GetAll<ClassSpec>().size(), 2u);
        EXPECT_EQ(GetGameData().GetAll<ClassSpec>().front().classId, ECharacterClass::Knight) << "id 순서";

        const auto* const knight = GetGameData().Get<ClassSpec>(ECharacterClass::Knight);
        ASSERT_NE(knight, nullptr);
        EXPECT_EQ(knight->maxHp, 150);
        EXPECT_FLOAT_EQ(knight->moveSpeed, 30.0f);
        EXPECT_EQ(knight->attackSkill, Common::ESkill::Melee);
        EXPECT_FLOAT_EQ(knight->attack.range, 5.0f);
        EXPECT_EQ(knight->attack.cooldownMs, 600);
        EXPECT_EQ(knight->attack.damage, 20);

        const auto* const mage = GetGameData().Get<ClassSpec>(ECharacterClass::Mage);
        ASSERT_NE(mage, nullptr);
        EXPECT_EQ(mage->maxHp, 90);
        EXPECT_FLOAT_EQ(mage->moveSpeed, 27.0f);
        EXPECT_EQ(mage->attackSkill, Common::ESkill::Ranged);
        EXPECT_FLOAT_EQ(mage->attack.range, 20.0f);
        EXPECT_EQ(mage->attack.cooldownMs, 1000);
        EXPECT_EQ(mage->attack.damage, 15);

        EXPECT_EQ(GetGameData().Get<ClassSpec>(ECharacterClass::None), nullptr);
    }

    // 표와 코드(Common::ECharacterClass)가 어긋나면 뜨지 않는다: 코드에 없는 id, id 와 다른 key, 빠진 직업, 겹친 id.
    TEST_F(ClassTableTest, RowsThatDisagreeWithTheCodeStopWithFileAndLine)
    {
        constexpr std::string_view kMage = "2,mage,마법사,mage,90,27,ranged,20,1000,15\n";
        ExpectThrow("1,knight,기사,knight,150,30,melee,5,600,20\n3,archer,궁수,mage,80,30,ranged,20,900,10\n" + std::string(kMage),
                    "classes.csv:3 id 코드에 없는 직업 id 3");
        ExpectThrow("1,mage,기사,knight,150,30,melee,5,600,20\n" + std::string(kMage), "classes.csv:2 key id 1 의 key 는 'knight'");
        ExpectThrow(std::string(kMage), "classes.csv 직업 'knight'(id 1) 줄이 없다");
        ExpectThrow("1,knight,기사,knight,150,30,melee,5,600,20\n" + std::string(kMage) + std::string(kMage), "classes.csv:4 id id 2 가 겹친다");
    }

    // 범위: 사거리는 시야 한 칸 - 고스트 여유(22) 이하, 이동 속도는 30 이하(고스트 사거리 여유의 전제), 기본 공격은 melee·ranged.
    TEST_F(ClassTableTest, OutOfRangeValuesStopWithFileAndLine)
    {
        constexpr std::string_view kKnight = "1,knight,기사,knight,150,30,melee,5,600,20\n";
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,27,ranged,23,1000,15\n", "classes.csv:3 attack_range");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,31,ranged,20,1000,15\n", "classes.csv:3 move_speed");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,0,27,ranged,20,1000,15\n", "classes.csv:3 hp");
        ExpectThrow(std::string(kKnight) + "2,mage,마법사,mage,90,27,magic,20,1000,15\n", "classes.csv:3 attack 모르는 기본 공격: 'magic'");
    }
}
