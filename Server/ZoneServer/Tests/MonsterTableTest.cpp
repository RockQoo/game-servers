#include <gtest/gtest.h>

#include "Data/MonsterTable.h"
#include "Data/ZoneTable.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace
{
    using Common::ZoneId;

    // 2x2 = 존 1~4.
    [[nodiscard]] MonsterTable ParseTables(const std::string_view monsters, const std::string_view spawns)
    {
        static const auto zones = ZoneTable::Parse("id,column,row,size\n1,0,0,200\n2,1,0,200\n3,0,1,200\n4,1,1,200\n");
        return MonsterTable::Parse(monsters, spawns, zones);
    }

    constexpr std::string_view kMonsters =
        "id,key,name,model,height,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n"
        "2,orc,오크,orc_brute,2.1,120,14,14,40,6,2000,15,12,Claw\n"
        "1,goblin,고블린,goblin,1.2,40,20,8,25,4,1200,4,3,Feather\n";

    TEST(MonsterTableTest, ReadsServerColumnsAndIgnoresClientOnlyOnes)
    {
        const auto table = ParseTables(kMonsters, "zone,monster,count\n");
        ASSERT_EQ(table.GetMonsterCount(), 2u);

        const auto* const orc = table.Find(2);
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
        EXPECT_EQ(table.Find(3), nullptr);
    }

    TEST(MonsterTableTest, SpawnListInterleavesKindsPerZone)
    {
        const auto table = ParseTables(kMonsters, "zone,monster,count\n1,1,3\n1,2,1\n2,2,2\n");

        const auto zone1 = table.SpawnListFor(ZoneId{1});
        ASSERT_EQ(zone1.size(), 4u);
        EXPECT_EQ(zone1[0]->templateId, 1);
        EXPECT_EQ(zone1[1]->templateId, 2) << "종류를 번갈아 섞는다";
        EXPECT_EQ(zone1[2]->templateId, 1);
        EXPECT_EQ(zone1[3]->templateId, 1);

        EXPECT_EQ(table.SpawnListFor(ZoneId{2}).size(), 2u);
        EXPECT_TRUE(table.SpawnListFor(ZoneId{3}).empty()) << "줄이 없는 존은 몬스터 없이 뜬다";
    }

    TEST(MonsterTableTest, SpecAddressesSurviveMovingTheTable)
    {
        auto table = ParseTables(kMonsters, "zone,monster,count\n1,2,1\n");
        const auto* const before = table.SpawnListFor(ZoneId{1}).front();
        const MonsterTable moved = std::move(table);
        EXPECT_EQ(moved.SpawnListFor(ZoneId{1}).front(), before) << "MonsterSpawner 가 들고 있는 주소가 그대로다";
        EXPECT_EQ(moved.Find(2), before);
    }

    TEST(MonsterTableTest, AiColumnPicksTheBehaviorTreeAndDefaultsToMelee)
    {
        const auto table = ParseTables(
            "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai\n"
            "1,40,20,8,25,4,1200,4,3,None,melee\n2,40,20,8,25,4,1200,4,3,None,ranged\n3,40,20,8,25,4,1200,4,3,None,coward\n"
            "4,40,20,8,25,4,1200,4,3,None,pack\n5,40,20,8,25,4,1200,4,3,None,patrol\n6,40,20,8,25,4,1200,4,3,None,boss\n",
            "zone,monster,count\n");
        constexpr std::array kExpected{EMonsterAi::Melee, EMonsterAi::Ranged, EMonsterAi::Coward,
                                       EMonsterAi::Pack, EMonsterAi::Patrol, EMonsterAi::Boss};
        for (uint8_t id = 1; id <= kExpected.size(); ++id)
        {
            ASSERT_NE(table.Find(id), nullptr);
            EXPECT_EQ(table.Find(id)->ai, kExpected[id - 1u]) << "id " << int{id};
        }

        // ai 열이 없는 표는 전부 melee.
        EXPECT_EQ(ParseTables(kMonsters, "zone,monster,count\n").Find(1)->ai, EMonsterAi::Melee);
    }

    TEST(MonsterTableTest, BadRowsStopWithFileAndLine)
    {
        const auto expectThrow = [](const std::string_view monsters, const std::string_view spawns, const std::string_view expected)
        {
            try
            {
                (void)ParseTables(monsters, spawns);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
        };

        const std::string header = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n";
        expectThrow(header + "1,0,20,8,25,4,1200,4,3,Feather\n", "zone,monster,count\n", "monsters.csv:2 hp");
        expectThrow(header + "1,40,20,8,25,4,1200,4,3,Gem\n", "zone,monster,count\n", "모르는 아이템");
        expectThrow(header + "1,40,20,8,25,4,1200,4,3,None\n1,40,20,8,25,4,1200,4,3,None\n", "zone,monster,count\n", "겹친다");
        expectThrow(kMonsters, "zone,monster,count\n1,9,1\n", "spawns.csv:2 monster monsters.csv 에 없는 id 9");
        expectThrow(kMonsters, "zone,monster,count\n1,1,40\n1,2,30\n", "64 를 넘는다");
        expectThrow("id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai\n1,40,20,8,25,4,1200,4,3,None,sniper\n",
                    "zone,monster,count\n", "monsters.csv:2 ai 모르는 ai: 'sniper'");
        // 리뷰 C1-11: 월드에 없는 존(2x2 = 1~4 밖) 줄은 오타라 조용히 버리지 않고 멈춘다.
        expectThrow(kMonsters, "zone,monster,count\n5,1,3\n", "spawns.csv:2 zone");
    }
}
