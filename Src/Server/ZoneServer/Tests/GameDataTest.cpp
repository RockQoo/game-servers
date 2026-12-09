#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "TestClasses.h"

#include "Server/Core/Src/Base/CoreException.h"

namespace
{
    using Common::ZoneId;

    constexpr std::string_view kMonsters = "id,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item\n1,40,20,8,25,4,1200,4,3,\n";
    constexpr std::string_view kNoSpawns = "zone,monster,count\n";
    constexpr std::string_view kClasses = TestSupport::kTestClassesCsv;

    class GameDataTest : public ::testing::Test
    {
    protected:
        void TearDown() override { GameData::Unload(); }

        static void ExpectThrow(const std::string_view zonesCsv, const std::string_view expected)
        {
            try
            {
                GameData::LoadFromText(zonesCsv, kMonsters, kNoSpawns, kClasses, TestSupport::kTestSkillsCsv);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
            EXPECT_FALSE(GameData::IsLoaded()) << expected;
        }
    };

    TEST_F(GameDataTest, GetGameDataBeforeLoadThrowsInsteadOfReturningNull)
    {
        EXPECT_FALSE(GameData::IsLoaded());
        EXPECT_THROW((void)GetGameData(), Core::CoreException);
    }

    TEST_F(GameDataTest, ZoneGridCellsBecomeZoneBoundsWithRowZeroOnTop)
    {
        GameData::LoadFromText("id,key,name,column,row,size\n4,d,라,1,1,200\n1,a,가,0,0,200\n2,b,나,1,0,200\n3,c,다,0,1,200\n",
                               kMonsters, kNoSpawns, kClasses, TestSupport::kTestSkillsCsv);
        ASSERT_EQ(GetGameData().GetAll<ZoneDef>().size(), 4u);
        EXPECT_EQ(GetGameData().GetAll<ZoneDef>().front().zoneId, ZoneId{1}) << "id 순서";

        const auto* const one = GetGameData().Get<ZoneDef>(ZoneId{1});
        ASSERT_NE(one, nullptr);
        EXPECT_FLOAT_EQ(one->xMin, 0.0f);
        EXPECT_FLOAT_EQ(one->xMax, 200.0f);
        EXPECT_FLOAT_EQ(one->yMin, 200.0f) << "행 0 이 위쪽(y 가 큰 쪽)";
        EXPECT_FLOAT_EQ(one->yMax, 400.0f);

        const auto* const four = GetGameData().Get<ZoneDef>(ZoneId{4});
        ASSERT_NE(four, nullptr);
        EXPECT_FLOAT_EQ(four->xMin, 200.0f);
        EXPECT_FLOAT_EQ(four->yMin, 0.0f);
        EXPECT_EQ(GetGameData().Get<ZoneDef>(ZoneId{5}), nullptr);
    }

    TEST_F(GameDataTest, BadZoneLayoutsStopWithFileAndLine)
    {
        const std::string header = "id,column,row,size\n";
        // Load: 표 하나 안에서.
        ExpectThrow(header + "0,0,0,200\n", "zones.csv:2 id");
        ExpectThrow(header + "1,0,0,200\n1,1,0,200\n", "zones.csv:3 id 존 1 이 겹친다");
        ExpectThrow(header + "1,0,0,200\n2,0,0,200\n", "zones.csv:3 column 칸 (0,0) 에 존 1 이 이미 있다");
        ExpectThrow(header + "1,0,0,200\n2,1,0,100\n", "zones.csv:3 size 한 변 100 이 존 1 의 200 와 다르다");
        ExpectThrow(header + "1,0,0,210\n", "zones.csv:2 size 한 변 210 이 시야 칸 25 의 배수가 아니다");
        // PostLoad: 표 전체를 봐야 아는 것.
        ExpectThrow(header, "zones.csv 에 존이 하나도 없다");
        ExpectThrow(header + "1,0,0,200\n2,1,1,200\n", "격자 2x2 에 빈 칸이 있다");
    }

    TEST_F(GameDataTest, AFailedLoadKeepsThePreviousData)
    {
        GameData::LoadFromText("id,column,row,size\n1,0,0,200\n", kMonsters, kNoSpawns, kClasses, TestSupport::kTestSkillsCsv);
        const auto* const before = &GetGameData();
        EXPECT_THROW(GameData::LoadFromText("id,column,row,size\n", kMonsters, kNoSpawns, kClasses, TestSupport::kTestSkillsCsv), Core::CoreException);
        EXPECT_EQ(&GetGameData(), before) << "다 만든 뒤에만 바꾼다";
    }

    // 실제 Shared/Data/*.csv: 표를 고친 커밋이 서버를 못 뜨게 만들면 여기서 먼저 걸린다.
    TEST_F(GameDataTest, ShippedDataLoadsAndSpawnsIntoEveryZone)
    {
        const auto dataDir = std::filesystem::path(__FILE__).parent_path() / ".." / ".." / ".." / ".." / "Shared" / "Data";
        ASSERT_TRUE(std::filesystem::exists(dataDir / "zones.csv")) << dataDir.string();

        GameData::Load(dataDir.string());
        EXPECT_FALSE(GetGameData().GetAll<ZoneDef>().empty());
        EXPECT_FALSE(GetGameData().GetAll<MonsterSpec>().empty());
        // classes.csv 의 뜻(기사 HP 높고 근접, 마법사 HP 낮고 사거리 길다)이 뒤집히면 걸린다.
        const auto* const knight = GetGameData().Get<ClassSpec>(Common::ECharacterClass::Knight);
        const auto* const mage = GetGameData().Get<ClassSpec>(Common::ECharacterClass::Mage);
        ASSERT_NE(knight, nullptr);
        ASSERT_NE(mage, nullptr);
        EXPECT_GT(knight->maxHp, mage->maxHp);
        EXPECT_EQ(knight->BasicAttack().id, TestSupport::kMeleeSkill);
        EXPECT_EQ(mage->BasicAttack().id, TestSupport::kRangedSkill);
        EXPECT_LT(knight->BasicAttack().range, mage->BasicAttack().range);
        // 입장 존(가장 작은 id = 마을, World ZoneRegistry::FindEntryPoint)만 몬스터가 없고 나머지는 사냥터다. 자세히: Docs/zone-layout.html
        const auto zones = GetGameData().GetAll<ZoneDef>();
        ASSERT_FALSE(zones.empty());
        auto entry = zones.front().zoneId;
        for (const auto& def : zones)
        {
            entry = def.zoneId.Value() < entry.Value() ? def.zoneId : entry;
        }
        for (const auto& def : zones)
        {
            const auto* const spawns = GetGameData().Get<ZoneSpawnList>(def.zoneId);
            if (def.zoneId == entry)
            {
                EXPECT_EQ(spawns, nullptr) << "입장 존 " << entry.Value() << " 에는 몬스터를 세우지 않는다";
                continue;
            }
            ASSERT_NE(spawns, nullptr) << "존 " << def.zoneId.Value() << " 에 몬스터가 없다";
            EXPECT_LE(spawns->monsters.size() + spawns->fixed.size(),
                      static_cast<size_t>(GetGameData().Get<ZoneRow>(def.zoneId)->maxMonsters));
        }
    }

    TEST_F(GameDataTest, SpawnRowsWithAPositionStandThereInsteadOfTheGrid)
    {
        constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n";
        GameData::LoadFromText(kZones, kMonsters, "zone,monster,count,x,y\n1,1,3,,\n1,1,1,197,100\n", kClasses, TestSupport::kTestSkillsCsv);
        const auto* const spawns = GetGameData().Get<ZoneSpawnList>(ZoneId{1});
        ASSERT_NE(spawns, nullptr);
        EXPECT_EQ(spawns->monsters.size(), 3u) << "격자 배치는 x·y 없는 줄만";
        ASSERT_EQ(spawns->fixed.size(), 1u);
        EXPECT_FLOAT_EQ(spawns->fixed.front().offset.x, 197.0f);
        EXPECT_FLOAT_EQ(spawns->fixed.front().offset.y, 100.0f);
        GameData::Unload();

        const auto expectThrow = [&](const std::string_view spawnsCsv, const std::string_view expected)
        {
            try
            {
                GameData::LoadFromText(kZones, kMonsters, spawnsCsv, kClasses, TestSupport::kTestSkillsCsv);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
        };
        expectThrow("zone,monster,count,x,y\n1,1,1,200,10\n", "spawns.csv:2 x 존 1 가로(200) 밖이다");
        expectThrow("zone,monster,count,x,y\n1,1,1,10,200\n", "spawns.csv:2 y 존 1 세로(200) 밖이다");
        expectThrow("zone,monster,count,x,y\n1,1,2,10,10\n", "spawns.csv:2 count 자리(x·y)에 여러 마리(count 2)를 세우려면 radius 가 있어야 한다");
    }

    // 몰이 스폰. 자세히: Docs/farming.html
    TEST_F(GameDataTest, DriveSpawnRowsRingThePointWithTheirOwnRespawn)
    {
        constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n";
        GameData::LoadFromText(kZones, kMonsters, "zone,monster,count,x,y,radius,respawn_ms\n1,1,2,,,,\n1,1,4,40,160,10,1000\n1,1,1,197,100,,\n",
                               kClasses, TestSupport::kTestSkillsCsv);
        const auto* const spawns = GetGameData().Get<ZoneSpawnList>(ZoneId{1});
        ASSERT_NE(spawns, nullptr);
        EXPECT_EQ(spawns->monsters.size(), 2u);
        ASSERT_EQ(spawns->fixed.size(), 5u) << "몰이 4 + 고정 1";
        for (const auto& fixed : spawns->fixed | std::views::take(4))
        {
            EXPECT_NEAR(std::hypot(fixed.offset.x - 40.0f, fixed.offset.y - 160.0f), 10.0f, 0.001f) << "둘레 원 위";
            ASSERT_TRUE(fixed.respawn.has_value());
            EXPECT_EQ(fixed.respawn->count(), 1000);
        }
        EXPECT_NEAR(spawns->fixed[0].offset.x, 50.0f, 0.001f) << "0도부터 고르게";
        EXPECT_NEAR(spawns->fixed[1].offset.y, 170.0f, 0.001f) << "90도";
        EXPECT_FALSE(spawns->fixed[4].respawn.has_value()) << "respawn_ms 를 비운 줄은 기본";
        EXPECT_FALSE(spawns->fixed[0].corpse.has_value()) << "corpse_ms 열이 없으면 기본";
        GameData::Unload();

        // 학살 숲 줄: 시체·부활 모두 0.
        GameData::LoadFromText(kZones, kMonsters, "zone,monster,count,x,y,radius,respawn_ms,corpse_ms\n1,1,3,40,160,5,0,0\n1,1,1,197,100,,,\n",
                               kClasses, TestSupport::kTestSkillsCsv);
        const auto& slaughter = GetGameData().Get<ZoneSpawnList>(ZoneId{1})->fixed;
        ASSERT_EQ(slaughter.size(), 4u);
        ASSERT_TRUE(slaughter[0].corpse.has_value());
        EXPECT_EQ(slaughter[0].corpse->count(), 0);
        EXPECT_EQ(slaughter[0].respawn->count(), 0);
        EXPECT_FALSE(slaughter[3].corpse.has_value()) << "비운 칸은 기본";
        GameData::Unload();

        const auto expectThrow = [&](const std::string_view spawnsCsv, const std::string_view expected)
        {
            try
            {
                GameData::LoadFromText(kZones, kMonsters, spawnsCsv, kClasses, TestSupport::kTestSkillsCsv);
                ADD_FAILURE() << "던지지 않았다: " << expected;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
            EXPECT_FALSE(GameData::IsLoaded()) << expected;
        };
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,4,195,100,10,\n", "spawns.csv:2 x 존 1 가로(200) 밖이다");
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,4,100,5,10,\n", "spawns.csv:2 y 존 1 세로(200) 밖이다");
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,4,,,10,\n", "spawns.csv:2 radius radius·respawn_ms·corpse_ms 는 자리(x·y)를 적은 줄만");
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,4,,,,500\n", "spawns.csv:2 respawn_ms radius·respawn_ms·corpse_ms 는 자리(x·y)를 적은 줄만");
        expectThrow("zone,monster,count,x,y,radius,respawn_ms,corpse_ms\n1,1,4,,,,,0\n", "spawns.csv:2 corpse_ms radius·respawn_ms·corpse_ms 는 자리(x·y)를 적은 줄만");
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,40,40,160,10,\n1,1,30,,,,\n", "count 존 1 의 몬스터가 64 를 넘는다");
        // 한 마리(count 1)에 radius 를 적으면 조용히 무시하지 않고 막는다. 0 도 마찬가지(비워 둔다).
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,1,40,160,10,\n", "spawns.csv:2 radius radius 는 여러 마리(count 2 이상)일 때만 쓴다");
        expectThrow("zone,monster,count,x,y,radius,respawn_ms\n1,1,1,40,160,0,\n", "spawns.csv:2 radius radius 는 여러 마리(count 2 이상)일 때만 쓴다");
    }

    // 배수(zone.cfg spawn.scale)가 1 보다 크면 존 상한(zones.csv max_monsters)을 보지 않는다(ZoneApp 이 경고를 남긴다).
    TEST_F(GameDataTest, SpawnScaleMultipliesGridAndRingCountsButNotSinglePoints)
    {
        constexpr std::string_view kSpawns = "zone,monster,count,x,y,radius,respawn_ms\n1,1,3,,,,\n1,1,4,40,160,10,1000\n1,1,1,197,100,,\n";
        GameData::LoadFromText("id,column,row,size,max_monsters\n1,0,0,200,8\n", kMonsters, kSpawns, kClasses, TestSupport::kTestSkillsCsv);
        EXPECT_EQ(GetGameData().Get<ZoneRow>(ZoneId{1})->maxMonsters, 8);

        const auto where = [](const size_t index) { return std::format("spawns.csv {}번째 줄", index + 1); };
        const auto scaled = BuildZoneSpawnList(GetGameData(), GetGameData().GetAll<SpawnRow>(), ZoneId{1}, 3, where);
        EXPECT_EQ(scaled.zoneId, ZoneId{1});
        EXPECT_EQ(scaled.monsters.size(), 9u) << "격자 3 x 3";
        ASSERT_EQ(scaled.fixed.size(), 13u) << "원 둘레 4 x 3 + 한 점 1(곱하지 않음), 합 22 는 존 상한 8 을 넘어도 막지 않는다";
        for (const auto& fixed : scaled.fixed | std::views::take(12))
        {
            EXPECT_NEAR(std::hypot(fixed.offset.x - 40.0f, fixed.offset.y - 160.0f), 10.0f, 0.001f) << "늘어난 수도 같은 원 위";
            ASSERT_TRUE(fixed.respawn.has_value());
            EXPECT_EQ(fixed.respawn->count(), 1000);
        }
        EXPECT_NEAR(scaled.fixed[3].offset.y, 170.0f, 0.001f) << "12마리로 다시 고르게 편다(3번째 = 90도)";
        EXPECT_FLOAT_EQ(scaled.fixed[12].offset.x, 197.0f) << "한 점 자리는 그대로";

        const auto same = BuildZoneSpawnList(GetGameData(), GetGameData().GetAll<SpawnRow>(), ZoneId{1}, 1, where);
        EXPECT_EQ(same.monsters.size(), GetGameData().Get<ZoneSpawnList>(ZoneId{1})->monsters.size()) << "배수 1 은 읽은 것과 같다";
        EXPECT_EQ(same.fixed.size(), 5u);
        GameData::Unload();

        // 배수 1(읽을 때)은 존마다의 상한을 본다.
        try
        {
            GameData::LoadFromText("id,column,row,size,max_monsters\n1,0,0,200,4\n", kMonsters, kSpawns, kClasses, TestSupport::kTestSkillsCsv);
            ADD_FAILURE() << "던지지 않았다";
        }
        catch (const Core::CoreException& ex)
        {
            EXPECT_NE(std::string_view(ex.what()).find("spawns.csv:3 count 존 1 의 몬스터가 4 를 넘는다"), std::string_view::npos) << ex.what();
        }
        EXPECT_FALSE(GameData::IsLoaded());
    }

    // 하나만 적은 실수가 격자 배치로 조용히 넘어가지 않게 기동을 멈춘다.
    TEST_F(GameDataTest, SpawnPositionNeedsBothXAndY)
    {
        constexpr std::string_view kZones = "id,column,row,size\n1,0,0,200\n";
        // 어느 검사가 던졌는지 메시지로 확인한다.
        const auto expectThrow = [&](const std::string_view spawnsCsv, const std::string_view expected)
        {
            try
            {
                GameData::LoadFromText(kZones, kMonsters, spawnsCsv, kClasses, TestSupport::kTestSkillsCsv);
                ADD_FAILURE() << "던지지 않았다: " << spawnsCsv;
            }
            catch (const Core::CoreException& ex)
            {
                EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
            }
            GameData::Unload();
        };
        expectThrow("zone,monster,count,x\n1,1,1,197\n", "spawns.csv 자리 열은 x·y 를 같이 둔다");
        expectThrow("zone,monster,count,y\n1,1,1,100\n", "spawns.csv 자리 열은 x·y 를 같이 둔다");
        expectThrow("zone,monster,count,x,y\n1,1,1,197,\n", "spawns.csv:2 y 실수가 아니다");
        expectThrow("zone,monster,count,x,y\n1,1,1,,100\n", "spawns.csv:2 x 실수가 아니다");
    }

    TEST_F(GameDataTest, MissingFileStopsTheLoad)
    {
        EXPECT_THROW(GameData::Load("no-such-data-dir"), Core::CoreException);
        EXPECT_FALSE(GameData::IsLoaded());
    }

    // ── 아이템·NPC·상점 표(Docs/npc-shop.html) ─────────────────────────────────

    constexpr std::string_view kShopZones = "id,column,row,size\n1,0,0,200\n";
    constexpr std::string_view kShopItems =
        "id,item_type,stackable,hp,mp,buy_price,sell_price\n1,material,1,0,0,0,2\n4,potion,1,50,0,20,5\n";
    constexpr std::string_view kShopNpcs = "id,zone,x,y,role\n1,1,10,10,shop\n2,1,20,20,villager\n";

    void ExpectShopThrow(const std::string_view items, const std::string_view npcs, const std::string_view shop, const std::string_view expected)
    {
        try
        {
            GameData::LoadFromText(kShopZones, kMonsters, kNoSpawns, kClasses, TestSupport::kTestSkillsCsv, GameData::kFlatLevelsCsv, items, npcs, shop);
            ADD_FAILURE() << "던지지 않았다: " << expected;
        }
        catch (const Core::CoreException& ex)
        {
            EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
        }
        EXPECT_FALSE(GameData::IsLoaded()) << expected;
    }

    TEST_F(GameDataTest, BadItemsAndShopRowsStopWithFileAndLine)
    {
        ExpectShopThrow("id,item_type,stackable,hp,mp,buy_price,sell_price\n4,potion,1,50,0,5,5\n", kShopNpcs, "id,npc_id,item_id\n",
                        "items.csv:2 buy_price 사는 값 5 은 파는 값 5 보다 커야 한다");
        ExpectShopThrow("id,item_type,stackable,hp,mp,buy_price,sell_price\n4,potion,1,0,0,20,5\n", kShopNpcs, "id,npc_id,item_id\n",
                        "물약은 hp·mp 중 하나가 있어야 한다");
        ExpectShopThrow(kShopItems, kShopNpcs, "id,npc_id,item_id\n1,1,4\n2,1,4\n", "NPC 1 가 아이템 4 을 두 번 판다");
        ExpectShopThrow(kShopItems, kShopNpcs, "id,npc_id,item_id\n1,2,4\n", "NPC 2 는 상점(role shop)이 아니다");
        ExpectShopThrow(kShopItems, kShopNpcs, "id,npc_id,item_id\n1,1,1\n", "아이템 1 은 사는 값(buy_price)이 없다");
        ExpectShopThrow(kShopItems, kShopNpcs, "id,npc_id,item_id\n1,1,9\n", "9");
        ExpectShopThrow(kShopItems, "id,zone,x,y,role\n1,7,10,10,shop\n", "id,npc_id,item_id\n", "7");
    }

    TEST_F(GameDataTest, ShippedShopSellsPotionsInTheEntryZoneAndOnlyTheMageSpendsMpOnItsBasicKit)
    {
        const auto dataDir = std::filesystem::path(__FILE__).parent_path() / ".." / ".." / ".." / ".." / "Shared" / "Data";
        GameData::Load(dataDir.string());

        const auto shops = GetGameData().GetAll<NpcRow>() | std::views::filter([](const NpcRow& npc) { return npc.role == ENpcRole::Shop; })
            | std::ranges::to<std::vector>();
        ASSERT_FALSE(shops.empty());
        const auto entry = std::ranges::min(GetGameData().GetAll<ZoneDef>(), {}, [](const ZoneDef& def) { return def.zoneId.Value(); }).zoneId;
        EXPECT_EQ(shops.front().zone, entry) << "상점은 마을(입장 존)에 있다";

        // HP·MP 물약이 다 상점에 있다.
        bool sellsHp = false;
        bool sellsMp = false;
        for (const auto& row : GetGameData().GetAll<NpcShopItemRow>())
        {
            const auto* const item = GetGameData().Get<ItemRow>(row.itemId);
            ASSERT_NE(item, nullptr);
            EXPECT_GT(item->buyPrice, item->sellPrice);
            sellsHp = sellsHp || (item->itemType == EItemType::Potion && item->hp > 0);
            sellsMp = sellsMp || (item->itemType == EItemType::Potion && item->mp > 0);
        }
        EXPECT_TRUE(sellsHp);
        EXPECT_TRUE(sellsMp);

        // 기본 공격은 MP 를 쓰지 않는다(MP 가 바닥나도 싸울 수 있게, BotServer 도 이것에 기댄다). 기술 비용은 최대 MP 안이다.
        for (const auto& spec : GetGameData().GetAll<ClassSpec>())
        {
            EXPECT_GT(spec.maxMp, 0);
            EXPECT_EQ(spec.BasicAttack().mpCost, 0);
            for (const auto& skill : spec.Skills())
            {
                EXPECT_LE(skill.mpCost, spec.maxMp) << "기술 " << skill.id.Value();
            }
        }
    }
}
