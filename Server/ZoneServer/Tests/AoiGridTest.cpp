#include <gtest/gtest.h>

#include "Zone/AoiGrid.h"

#include <map>
#include <print>

// 시야 격자. 200x200 존을 25 칸으로 나누면 8x8 칸이다. 칸 거리 1 이하(3x3)면 Near, 2 이하(5x5)면 보인다(나머지가 Far).
namespace
{
    using Common::UnitId;
    using ERange = AoiGrid::ERange;

    [[nodiscard]] Unit::SPtr MakeUnit(const int64_t id, const float x = 0.0f, const float y = 0.0f)
    {
        return std::make_shared<Unit>(UnitId{id}, Unit::EType::Monster, Common::ZoneId{1}, x, y);
    }

    [[nodiscard]] std::vector<int64_t> Ids(const std::vector<Unit::SPtr>& units)
    {
        auto ids = units | std::views::transform([](const auto& unit) { return unit->GetUnitId().Value(); })
            | std::ranges::to<std::vector>();
        std::ranges::sort(ids);
        return ids;
    }

    class AoiGridTest : public ::testing::Test
    {
    protected:
        AoiGrid _grid{0.0f, 200.0f, 0.0f, 200.0f};

        // 한 행(y=10)의 열 0..5 에 1..6번을 하나씩 세운다.
        void PlaceRow()
        {
            for (const auto id : std::views::iota(1, 7))
            {
                (void)_grid.Enter(MakeUnit(id), 10.0f + 25.0f * static_cast<float>(id - 1), 10.0f);
            }
        }
    };

    TEST_F(AoiGridTest, EnterReturnsUnitsWithinTwoCellsAndNearIsOnlyOneCell)
    {
        EXPECT_TRUE(_grid.Enter(MakeUnit(1), 10.0f, 10.0f).empty()) << "첫 유닛은 볼 사람이 없다";
        EXPECT_TRUE(_grid.Enter(MakeUnit(2), 190.0f, 190.0f).empty()) << "(0,0)칸과 (7,7)칸은 멀다";

        EXPECT_EQ(Ids(_grid.Enter(MakeUnit(3), 60.0f, 60.0f)), (std::vector<int64_t>{1}))
            << "(2,2)칸은 (0,0)에서 두 칸(Far), (7,7)에서 다섯 칸";
        EXPECT_EQ(Ids(_grid.Visible(UnitId{3})), (std::vector<int64_t>{1, 3})) << "Visible 은 자기를 포함한다";
        EXPECT_EQ(Ids(_grid.Visible(UnitId{1})), (std::vector<int64_t>{1, 3})) << "보이는 관계는 대칭이다";
        EXPECT_EQ(Ids(_grid.Near(UnitId{3})), (std::vector<int64_t>{3})) << "1번은 Far 라 Near 에는 없다";
    }

    TEST_F(AoiGridTest, ForEachVisibleTellsNearFromFar)
    {
        PlaceRow();
        std::map<int64_t, ERange> ranges;
        _grid.ForEachVisible(UnitId{1}, [&](const Unit& unit, const ERange range) { ranges[unit.GetUnitId().Value()] = range; });

        EXPECT_EQ(ranges, (std::map<int64_t, ERange>{{1, ERange::Near}, {2, ERange::Near}, {3, ERange::Far}}))
            << "자기와 옆 칸은 Near, 두 칸 떨어지면 Far, 세 칸부터 안 보인다";
    }

    TEST_F(AoiGridTest, LeaveTellsWhoSawTheUnit)
    {
        (void)_grid.Enter(MakeUnit(1), 10.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(2), 60.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(3), 190.0f, 190.0f);

        EXPECT_EQ(Ids(_grid.Leave(UnitId{1})), (std::vector<int64_t>{2})) << "Far 로 보던 사람도 알아야 한다";
        EXPECT_FALSE(_grid.Contains(UnitId{1}));
        EXPECT_TRUE(_grid.Leave(UnitId{1}).empty()) << "두 번 빼도 아무 일 없다";
        EXPECT_EQ(_grid.Size(), 2u);
    }

    TEST_F(AoiGridTest, MovingWithinACellChangesNothing)
    {
        (void)_grid.Enter(MakeUnit(1), 10.0f, 10.0f);
        EXPECT_FALSE(_grid.Move(UnitId{1}, 24.0f, 1.0f).has_value());
        EXPECT_FALSE(_grid.Move(UnitId{9}, 50.0f, 50.0f).has_value()) << "격자에 없는 유닛";
    }

    TEST_F(AoiGridTest, CrossingACellReportsGainedLostAndPromoted)
    {
        PlaceRow();

        // 1번이 열 0 -> 1. 보이는 열이 0..2 -> 0..3: 4번(열 3)이 새로 보이고, 3번(열 2)은 Far 에서 Near 로 들어온다.
        auto moved = _grid.Move(UnitId{1}, 30.0f, 10.0f);
        ASSERT_TRUE(moved);
        EXPECT_TRUE(moved->lost.empty());
        EXPECT_EQ(Ids(moved->gained), (std::vector<int64_t>{4}));
        EXPECT_EQ(Ids(moved->promoted), (std::vector<int64_t>{3}));

        // 열 1 -> 4 순간 이동. 보이는 열이 0..3 -> 2..6:
        //   잃음 2번(열 1) / 새로 5·6번(열 4·5) / Far -> Near 4번(열 3) / Near -> Far 3번(열 2)은 알리지 않는다.
        moved = _grid.Move(UnitId{1}, 110.0f, 10.0f);
        ASSERT_TRUE(moved);
        EXPECT_EQ(Ids(moved->lost), (std::vector<int64_t>{2}));
        EXPECT_EQ(Ids(moved->gained), (std::vector<int64_t>{5, 6}));
        EXPECT_EQ(Ids(moved->promoted), (std::vector<int64_t>{4}));
        EXPECT_EQ(Ids(_grid.Near(UnitId{1})), (std::vector<int64_t>{1, 4, 5, 6}));
        EXPECT_EQ(Ids(_grid.Visible(UnitId{2})), (std::vector<int64_t>{2, 3, 4})) << "2번 쪽에서도 1번이 사라졌다";
    }

    TEST_F(AoiGridTest, OutsideCoordinatesStickToTheNearestEdgeCell)
    {
        // 경계를 막 넘어 존 이동을 기다리는 유닛도 격자에 남아 있어야 한다.
        (void)_grid.Enter(MakeUnit(1), 199.0f, 199.0f);
        EXPECT_EQ(Ids(_grid.Enter(MakeUnit(2), 240.0f, -30.0f)), (std::vector<int64_t>{})) << "(7,0)칸에 붙는다";
        EXPECT_EQ(Ids(_grid.Enter(MakeUnit(3), 220.0f, 220.0f)), (std::vector<int64_t>{1})) << "(7,7)칸에 붙는다";
    }

    TEST_F(AoiGridTest, ReEnteringTheSameUnitIsIgnored)
    {
        const auto unit = MakeUnit(1);
        (void)_grid.Enter(unit, 10.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(2), 12.0f, 12.0f);
        EXPECT_TRUE(_grid.Enter(unit, 12.0f, 12.0f).empty());
        EXPECT_EQ(_grid.Size(), 2u);
    }

    // 이동 한 번당 받는 사람 수. 같은 배치(8x8 칸 존에 200명 고르게)에서 넷을 센다:
    //   존 전체(AOI 전) / Near 3x3 만(Far 전) / 5x5 전부 틱마다(Far 없이 시야만 넓힌 것) / Near 틱마다 + Far 는 4틱에 한 번(지금).
    // 둘레 칸 수 평균: 3x3 은 한 변 (2x2 + 3x6) / 8 = 2.75 -> 7.6칸, 5x5 는 (3x2 + 4x2 + 5x4) / 8 = 4.25 -> 18.1칸(64칸 중).
    TEST_F(AoiGridTest, FanoutTargetsForNearAndFar)
    {
        constexpr int32_t kPlayers = 200;
        constexpr double kFarMoveTicks = 4.0;
        std::mt19937 random(7);
        std::uniform_real_distribution<float> coordinate(0.0f, 200.0f);
        for (const auto id : std::views::iota(1, kPlayers + 1))
        {
            (void)_grid.Enter(MakeUnit(id), coordinate(random), coordinate(random));
        }

        double nearTargets = 0;
        double farTargets = 0;
        for (const auto id : std::views::iota(1, kPlayers + 1))
        {
            _grid.ForEachVisible(UnitId{id}, [&](const Unit&, const ERange range)
            {
                (range == ERange::Near ? nearTargets : farTargets) += 1;
            });
        }
        const double perMove = 1.0 / kPlayers;
        const double nearOnly = nearTargets * perMove;
        const double everyTick = (nearTargets + farTargets) * perMove;
        const double nearAndFar = (nearTargets + farTargets / kFarMoveTicks) * perMove;

        std::println("[AOI] 이동 한 번당 받는 사람(틱당 평균): 존 전체 {} / Near 3x3 {:.1f} / 5x5 전부 {:.1f} / Near + Far(1/{}) {:.1f}",
                     kPlayers, nearOnly, everyTick, kFarMoveTicks, nearAndFar);
        std::println("[AOI] 같은 5x5 시야를 Far 로 보내면 x{:.2f}, Near 3x3 만 보던 때보다 x{:.2f}",
                     nearAndFar / everyTick, nearAndFar / nearOnly);

        EXPECT_LT(nearOnly / kPlayers, 0.2);
        EXPECT_GT(everyTick / kPlayers, 0.2);
        EXPECT_LT(nearAndFar, everyTick * 0.6) << "Far 를 덜 자주 보내 5x5 를 다 보내는 것보다 크게 준다";
    }
}
