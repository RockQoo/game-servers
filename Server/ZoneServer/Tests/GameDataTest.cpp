#include <gtest/gtest.h>

#include "Data/GameData.h"
#include "Data/ZoneTable.h"

#include "Server/Core/Src/Base/CoreException.h"

// 기동 전 데이터 읽기(GameData::Preload)와 존 배치 표(zones.csv). 틀린 표는 파일:줄과 함께 던져 서버가 뜨지 않는다.
namespace
{
    using Common::ZoneId;

    void ExpectThrow(const std::string_view zonesCsv, const std::string_view expected)
    {
        try
        {
            (void)ZoneTable::Parse(zonesCsv);
            ADD_FAILURE() << "던지지 않았다: " << expected;
        }
        catch (const Core::CoreException& ex)
        {
            EXPECT_NE(std::string_view(ex.what()).find(expected), std::string_view::npos) << ex.what();
        }
    }

    TEST(ZoneTableTest, GridCellsBecomeZoneBoundsWithRowZeroOnTop)
    {
        const auto zones = ZoneTable::Parse("id,key,name,column,row,size\n"
                                            "4,d,라,1,1,200\n1,a,가,0,0,200\n2,b,나,1,0,200\n3,c,다,0,1,200\n");
        ASSERT_EQ(zones.Zones().size(), 4u);
        EXPECT_EQ(zones.Zones().front().zoneId, ZoneId{1}) << "id 순서";

        const auto* const one = zones.Find(ZoneId{1});
        ASSERT_NE(one, nullptr);
        EXPECT_FLOAT_EQ(one->xMin, 0.0f);
        EXPECT_FLOAT_EQ(one->xMax, 200.0f);
        EXPECT_FLOAT_EQ(one->yMin, 200.0f) << "행 0 이 위쪽(y 가 큰 쪽)";
        EXPECT_FLOAT_EQ(one->yMax, 400.0f);

        const auto* const four = zones.Find(ZoneId{4});
        ASSERT_NE(four, nullptr);
        EXPECT_FLOAT_EQ(four->xMin, 200.0f);
        EXPECT_FLOAT_EQ(four->yMin, 0.0f);
        EXPECT_EQ(zones.Find(ZoneId{5}), nullptr);
    }

    TEST(ZoneTableTest, BadLayoutsStopWithFileAndLine)
    {
        const std::string header = "id,column,row,size\n";
        ExpectThrow(header, "zones.csv 에 존이 하나도 없다");
        ExpectThrow(header + "0,0,0,200\n", "zones.csv:2 id");
        ExpectThrow(header + "1,0,0,200\n1,1,0,200\n", "zones.csv:3 id 존 1 이 겹친다");
        ExpectThrow(header + "1,0,0,200\n2,0,0,200\n", "zones.csv:3 column 칸 (0,0) 에 존 1 이 이미 있다");
        ExpectThrow(header + "1,0,0,200\n2,1,0,100\n", "zones.csv:3 size 한 변 100 이 존 1 의 200 와 다르다");
        ExpectThrow(header + "1,0,0,210\n", "zones.csv:2 size 한 변 210 이 시야 칸 25 의 배수가 아니다");
        ExpectThrow(header + "1,0,0,200\n2,1,1,200\n", "격자 2x2 에 빈 칸이 있다");
    }

    // 저장소에 들어 있는 실제 Data/*.csv 가 서로 맞는다. 표를 고친 커밋이 서버를 못 뜨게 만들면 여기서 먼저 걸린다.
    TEST(GameDataTest, ShippedDataPreloadsAndSpawnsOnlyIntoKnownZones)
    {
        const auto dataDir = std::filesystem::path(__FILE__).parent_path() / ".." / ".." / ".." / "Data";
        ASSERT_TRUE(std::filesystem::exists(dataDir / "zones.csv")) << dataDir.string();

        const auto data = GameData::Preload(dataDir.string());
        EXPECT_FALSE(data.Zones().Zones().empty());
        EXPECT_GT(data.Monsters().GetMonsterCount(), 0u);
        for (const auto& def : data.Zones().Zones())
        {
            EXPECT_FALSE(data.Monsters().SpawnListFor(def.zoneId).empty()) << "존 " << def.zoneId.Value() << " 에 몬스터가 없다";
        }
    }

    TEST(GameDataTest, MissingFileStopsThePreload)
    {
        EXPECT_THROW((void)GameData::Preload("no-such-data-dir"), Core::CoreException);
    }
}
