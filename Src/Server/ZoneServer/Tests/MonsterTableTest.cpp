#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "TestClasses.h"

#include "Server/Core/Src/Base/CoreException.h"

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
            GameData::LoadFromText(kZones, monsters, spawns, TestSupport::kTestClassesCsv, TestSupport::kTestSkillsCsv);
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
        EXPECT_EQ(orc->dropPick, EDropPick::Item) << "drop_pick 열이 없으면 item";
        EXPECT_EQ(orc->dropChance, 30) << "drop_chance 열이 없으면 30%";
        EXPECT_EQ(GetGameData().Get<MonsterSpec>(3), nullptr);
    }

    TEST_F(MonsterTableTest, DropPickAndChanceColumns)
    {
        Load("id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,drop_pick,drop_chance\n"
             "1,40,20,8,25,4,1200,4,3,None,random,100\n2,40,20,8,25,4,1200,4,3,Fur,,0\n",
             "zone,monster,count\n");
        const auto* const random = GetGameData().Get<MonsterSpec>(1);
        ASSERT_NE(random, nullptr);
        EXPECT_EQ(random->dropPick, EDropPick::Random);
        EXPECT_EQ(random->dropChance, 100);
        const auto* const never = GetGameData().Get<MonsterSpec>(2);
        ASSERT_NE(never, nullptr);
        EXPECT_EQ(never->dropPick, EDropPick::Item) << "빈 칸은 item";
        EXPECT_EQ(never->dropChance, 0);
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
        Load("id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai,area_skill\n"
             "1,40,20,8,25,4,1200,4,3,None,melee,0\n2,40,20,8,25,4,1200,4,3,None,ranged,0\n3,40,20,8,25,4,1200,4,3,None,coward,0\n"
             "4,40,20,8,25,4,1200,4,3,None,pack,0\n5,40,20,8,25,4,1200,4,3,None,patrol,0\n6,40,20,8,25,4,1200,4,3,None,boss,20\n",
             "zone,monster,count\n");
        constexpr std::array kExpected{EMonsterAi::Melee, EMonsterAi::Ranged, EMonsterAi::Coward,
                                       EMonsterAi::Pack, EMonsterAi::Patrol, EMonsterAi::Boss};
        for (uint8_t id = 1; id <= kExpected.size(); ++id)
        {
            ASSERT_NE(GetGameData().Get<MonsterSpec>(id), nullptr);
            EXPECT_EQ(GetGameData().Get<MonsterSpec>(id)->ai, kExpected[id - 1u]) << "id " << int{id};
        }
        // 보스 광역은 skills.csv 줄(boss_slam) 수치 그대로다(PostLoad).
        const auto& slam = GetGameData().Get<MonsterSpec>(6)->areaSkill;
        EXPECT_EQ(slam.id, Common::SkillId{20});
        EXPECT_EQ(slam.shape, Common::ESkillShape::Circle);
        EXPECT_FLOAT_EQ(slam.size, 8.0f);
        EXPECT_EQ(slam.castMs, 1000);
        EXPECT_FALSE(GetGameData().Get<MonsterSpec>(1)->areaSkill.id.IsValid()) << "0 = 광역 없음";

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
        // 무작위 드롭에 아이템을 같이 적으면 어느 쪽인지 모른다.
        const std::string dropHeader = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,drop_pick,drop_chance\n";
        expectThrow(dropHeader + "1,40,20,8,25,4,1200,4,3,Fur,random,100\n", "zone,monster,count\n",
                    "monsters.csv:2 drop_item drop_pick 이 random 이면 drop_item 은 None 이다");
        expectThrow(dropHeader + "1,40,20,8,25,4,1200,4,3,None,random,101\n", "zone,monster,count\n", "monsters.csv:2 drop_chance");
        expectThrow(dropHeader + "1,40,20,8,25,4,1200,4,3,None,always,100\n", "zone,monster,count\n", "monsters.csv:2 drop_pick");
        // 보스는 광역 기술이 있어야 하고, 그 기술은 skills.csv 의 자기 둘레 원이다(뒤 둘은 PostLoad 가 본다).
        const std::string bossHeader = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai,area_skill\n";
        expectThrow(bossHeader + "1,40,20,8,25,4,1200,4,3,None,boss,0\n", "zone,monster,count\n", "boss 는 광역 기술(area_skill)이 있어야 한다");
        expectThrow(bossHeader + "1,40,20,8,25,4,1200,4,3,None,boss,2\n", "zone,monster,count\n", "circle+self)이 아니다: 2");
        expectThrow(bossHeader + "1,40,20,8,25,4,1200,4,3,None,boss,99\n", "zone,monster,count\n", "skills.csv 에 없거나");

        // PostLoad: 표 사이.
        expectThrow(kMonsters, "zone,monster,count\n1,9,1\n", "spawns.csv:2 monster monsters.csv 에 없는 id 9");
        expectThrow(kMonsters, "zone,monster,count\n1,1,40\n1,2,30\n", "64 를 넘는다");
        // 월드에 없는 존 줄은 오타라 조용히 버리지 않고 멈춘다.
        expectThrow(kMonsters, "zone,monster,count\n5,1,3\n", "spawns.csv:2 zone zones.csv 에 없는 존 5");
    }
}
