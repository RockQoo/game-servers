#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "TestClasses.h"

#include "Server/Core/Src/Base/CoreException.h"

// 몬스터 표(monsters.csv)와 배치 표(spawns.csv). GameData 를 문자열 표로 읽고 GetGameData().Get<...> 로 꺼낸다.
namespace
{
    using Common::ZoneId;

    // 2x2 = 존 1~4.
    constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n2,1,0,200\n3,0,1,200\n4,1,1,200\n";

    constexpr std::string_view kMonsters =
        "id,key,name,model,height,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n"
        "2,orc,오크,orc_brute,2.1,120,14,14,40,6,2000,15,12,Claw\n"
        "1,goblin,고블린,goblin,1.2,40,20,8,25,4,1200,4,3,Feather\n";

    class MonsterTableTest : public ::testing::Test
    {
    protected:
        void TearDown() override { GameData::Unload(); }

        static void Load(const std::string_view monsters, const std::string_view spawns)
        {
            GameData::LoadFromText(kZones, monsters, spawns, TestSupport::kTestClassesCsv);
        }
    };

    TEST_F(MonsterTableTest, ReadsServerColumnsAndIgnoresClientOnlyOnes)
    {
        Load(kMonsters, "zone,monster,count\n");
        ASSERT_EQ(GetGameData().GetAll<MonsterSpec>().size(), 2u);

        const auto* const orc = GetGameData().Get<MonsterSpec>(2);
        ASSERT_NE(orc, nullptr);
        EXPECT_EQ(orc->templateId, 2);
        EXPECT_EQ(orc->maxHp, 120);
        EXPECT_FLOAT_EQ(orc->speed, 14.0f);
        EXPECT_FLOAT_EQ(orc->aggroRadius, 14.0f);
        EXPECT_FLOAT_EQ(orc->leashRadius, 40.0f);
        EXPECT_FLOAT_EQ(orc->bite.range, 6.0f);
        EXPECT_EQ(orc->bite.cooldownMs, 2000);
        EXPECT_EQ(orc->bite.damage, 15);
        EXPECT_EQ(orc->dropGold, 12);
        EXPECT_EQ(orc->dropItem, EItemType::Claw);
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(3), nullptr);
    }

    TEST_F(MonsterTableTest, SpawnListInterleavesKindsPerZone)
    {
        Load(kMonsters, "zone,monster,count\n1,1,3\n1,2,1\n2,2,2\n");

        const auto* const zone1 = GetGameData().Get<ZoneSpawnList>(ZoneId{1});
        ASSERT_NE(zone1, nullptr);
        ASSERT_EQ(zone1->monsters.size(), 4u);
        EXPECT_EQ(zone1->monsters[0]->templateId, 1);
        EXPECT_EQ(zone1->monsters[1]->templateId, 2) << "종류를 번갈아 섞는다";
        EXPECT_EQ(zone1->monsters[2]->templateId, 1);
        EXPECT_EQ(zone1->monsters[3]->templateId, 1);

        EXPECT_EQ(GetGameData().Get<ZoneSpawnList>(ZoneId{2})->monsters.size(), 2u);
        EXPECT_EQ(GetGameData().Get<ZoneSpawnList>(ZoneId{3}), nullptr) << "줄이 없는 존은 몬스터 없이 뜬다";
    }

    TEST_F(MonsterTableTest, SpawnListPointsAtTheMonsterRow)
    {
        // PostLoad 가 몬스터 id 를 행 주소로 잇는다. MonsterSpawner 가 이 주소를 든다.
        Load(kMonsters, "zone,monster,count\n1,2,1\n");
        EXPECT_EQ(GetGameData().Get<ZoneSpawnList>(ZoneId{1})->monsters.front(), GetGameData().Get<MonsterSpec>(2));
    }

    TEST_F(MonsterTableTest, AiColumnPicksTheBehaviorTreeAndDefaultsToMelee)
    {
        Load("id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai\n"
             "1,40,20,8,25,4,1200,4,3,None,melee\n2,40,20,8,25,4,1200,4,3,None,ranged\n3,40,20,8,25,4,1200,4,3,None,coward\n"
             "4,40,20,8,25,4,1200,4,3,None,pack\n5,40,20,8,25,4,1200,4,3,None,patrol\n6,40,20,8,25,4,1200,4,3,None,boss\n",
             "zone,monster,count\n");
        constexpr std::array kExpected{EMonsterAi::Melee, EMonsterAi::Ranged, EMonsterAi::Coward,
                                       EMonsterAi::Pack, EMonsterAi::Patrol, EMonsterAi::Boss};
        for (uint8_t id = 1; id <= kExpected.size(); ++id)
        {
            ASSERT_NE(GetGameData().Get<MonsterSpec>(id), nullptr);
            EXPECT_EQ(GetGameData().Get<MonsterSpec>(id)->ai, kExpected[id - 1u]) << "id " << int{id};
        }

        // ai 열이 없는 표는 전부 melee.
        Load(kMonsters, "zone,monster,count\n");
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(1)->ai, EMonsterAi::Melee);
    }

    TEST_F(MonsterTableTest, BadRowsStopWithFileAndLine)
    {
        const auto expectThrow = [](const std::string_view monsters, const std::string_view spawns, const std::string_view expected)
        {
            try
            {
                Load(monsters, spawns);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
            EXPECT_FALSE(GameData::IsLoaded()) << "틀리면 전역은 비어 있다: " << expected;
        };

        // Load: 표 하나 안에서.
        const std::string header = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n";
        expectThrow(header + "1,0,20,8,25,4,1200,4,3,Feather\n", "zone,monster,count\n", "monsters.csv:2 hp");
        expectThrow(header + "1,40,20,8,25,4,1200,4,3,Gem\n", "zone,monster,count\n", "모르는 아이템");
        expectThrow(header + "1,40,20,8,25,4,1200,4,3,None\n1,40,20,8,25,4,1200,4,3,None\n", "zone,monster,count\n", "겹친다");
        expectThrow("id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai\n1,40,20,8,25,4,1200,4,3,None,sniper\n",
                    "zone,monster,count\n", "monsters.csv:2 ai 모르는 ai: 'sniper'");

        // PostLoad: 표 사이.
        expectThrow(kMonsters, "zone,monster,count\n1,9,1\n", "spawns.csv:2 monster monsters.csv 에 없는 id 9");
        expectThrow(kMonsters, "zone,monster,count\n1,1,40\n1,2,30\n", "64 를 넘는다");
        // 리뷰 C1-11: 월드에 없는 존(2x2 = 1~4 밖) 줄은 오타라 조용히 버리지 않고 멈춘다.
        expectThrow(kMonsters, "zone,monster,count\n5,1,3\n", "spawns.csv:2 zone zones.csv 에 없는 존 5");
    }
}
