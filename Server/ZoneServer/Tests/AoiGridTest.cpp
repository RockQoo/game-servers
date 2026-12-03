#include <gtest/gtest.h>

#include "Zone/AoiGrid.h"

#include <print>

// 시야 격자. 100x100 존을 25 칸으로 나누면 4x4 칸이고, 둘레 3x3 칸 안이면 서로 보인다.
namespace
{
    using Common::UnitId;

    [[nodiscard]] Unit::SPtr MakeUnit(const int64_t id, const float x = 0.0f, const float y = 0.0f)
    {
        return std::make_shared<Unit>(UnitId{id}, Unit::EType::Monster, Common::ZoneId{1}, x, y, 10);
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
        AoiGrid _grid{0.0f, 100.0f, 0.0f, 100.0f};
    };

    TEST_F(AoiGridTest, EnterReturnsOnlyUnitsInTheSurroundingCells)
    {
        EXPECT_TRUE(_grid.Enter(MakeUnit(1), 10.0f, 10.0f).empty()) << "첫 유닛은 볼 사람이 없다";
        EXPECT_TRUE(_grid.Enter(MakeUnit(2), 90.0f, 90.0f).empty()) << "(0,0)칸과 (3,3)칸은 멀다";

        EXPECT_EQ(Ids(_grid.Enter(MakeUnit(3), 30.0f, 30.0f)), (std::vector<int64_t>{1}))
            << "(1,1)칸은 (0,0)과 이웃이고 (3,3)과는 두 칸 떨어져 있다";
        EXPECT_EQ(Ids(_grid.Near(UnitId{3})), (std::vector<int64_t>{1, 3})) << "Near 는 자기를 포함한다";
        EXPECT_EQ(Ids(_grid.Near(UnitId{1})), (std::vector<int64_t>{1, 3})) << "보이는 관계는 대칭이다";
    }

    TEST_F(AoiGridTest, LeaveTellsWhoSawTheUnit)
    {
        (void)_grid.Enter(MakeUnit(1), 10.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(2), 20.0f, 20.0f);
        (void)_grid.Enter(MakeUnit(3), 90.0f, 90.0f);

        EXPECT_EQ(Ids(_grid.Leave(UnitId{1})), (std::vector<int64_t>{2}));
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

    TEST_F(AoiGridTest, CrossingACellReportsTheDifferenceBothWays)
    {
        // 열 0..3 에 하나씩 같은 행으로 세운다. 1번이 열 0 -> 열 1 로 가면 열 2 가 새로 보이고 잃는 것은 없다.
        (void)_grid.Enter(MakeUnit(1), 10.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(2), 35.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(3), 60.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(4), 85.0f, 10.0f);

        auto moved = _grid.Move(UnitId{1}, 30.0f, 10.0f);
        ASSERT_TRUE(moved);
        EXPECT_TRUE(moved->lost.empty());
        EXPECT_EQ(Ids(moved->gained), (std::vector<int64_t>{3}));

        // 열 1 -> 열 3 으로 순간 이동. 둘레가 열 0..2 에서 열 2..3 이 되어 2번(열 1)을 잃고, 3번은 그대로, 4번이 새로.
        moved = _grid.Move(UnitId{1}, 80.0f, 10.0f);
        ASSERT_TRUE(moved);
        EXPECT_EQ(Ids(moved->lost), (std::vector<int64_t>{2}));
        EXPECT_EQ(Ids(moved->gained), (std::vector<int64_t>{4}));
        EXPECT_EQ(Ids(_grid.Near(UnitId{1})), (std::vector<int64_t>{1, 3, 4}));
        EXPECT_EQ(Ids(_grid.Near(UnitId{2})), (std::vector<int64_t>{2, 3})) << "2번 쪽에서도 1번이 사라졌다";
    }

    TEST_F(AoiGridTest, OutsideCoordinatesStickToTheNearestEdgeCell)
    {
        // 경계를 막 넘어 존 이동을 기다리는 유닛도 격자에 남아 있어야 한다.
        (void)_grid.Enter(MakeUnit(1), 99.0f, 99.0f);
        EXPECT_EQ(Ids(_grid.Enter(MakeUnit(2), 140.0f, -30.0f)), (std::vector<int64_t>{})) << "(3,0)칸에 붙는다";
        EXPECT_EQ(Ids(_grid.Enter(MakeUnit(3), 120.0f, 120.0f)), (std::vector<int64_t>{1})) << "(3,3)칸에 붙는다";
    }

    TEST_F(AoiGridTest, ReEnteringTheSameUnitIsIgnored)
    {
        const auto unit = MakeUnit(1);
        (void)_grid.Enter(unit, 10.0f, 10.0f);
        (void)_grid.Enter(MakeUnit(2), 12.0f, 12.0f);
        EXPECT_TRUE(_grid.Enter(unit, 12.0f, 12.0f).empty());
        EXPECT_EQ(_grid.Size(), 2u);
    }

    // 이동 통지를 받는 사람 수가 얼마나 줄었나. 존 전원에게 보내던 것(AOI 전)과 둘레에만 보내는 것(AOI 후)을
    // 같은 배치에서 센다. 4x4 칸 존에서 둘레 칸 수는 모서리 4, 변 6, 안쪽 9 라 평균 (4x4 + 6x8 + 9x4) / 16 = 6.25칸이고,
    // 사람이 고르게 퍼져 있으면 받는 사람이 존 인원의 6.25/16 = 0.39 배쯤 된다.
    TEST_F(AoiGridTest, FanoutTargetsShrinkComparedToTheWholeZone)
    {
        constexpr int32_t kPlayers = 200;
        std::mt19937 random(7);
        std::uniform_real_distribution<float> coordinate(0.0f, 100.0f);
        for (const auto id : std::views::iota(1, kPlayers + 1))
        {
            (void)_grid.Enter(MakeUnit(id), coordinate(random), coordinate(random));
        }

        size_t aoiTargets = 0;
        for (const auto id : std::views::iota(1, kPlayers + 1))
        {
            aoiTargets += _grid.Near(UnitId{id}).size();
        }
        const size_t zoneTargets = static_cast<size_t>(kPlayers) * kPlayers;
        const double ratio = static_cast<double>(aoiTargets) / static_cast<double>(zoneTargets);

        std::println("[AOI] 이동 한 번당 받는 사람: 존 전체 {} -> 둘레 {:.1f} (x{:.2f})", kPlayers,
                     static_cast<double>(aoiTargets) / kPlayers, ratio);

        EXPECT_LT(ratio, 0.5);
        EXPECT_GT(ratio, 0.25);
    }
}
