#include <gtest/gtest.h>

#include "App/ZoneConfig.h"
#include "Server/Common/Src/ContentLimit.h"

namespace
{
    class ZoneConfigTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto* const info = ::testing::UnitTest::GetInstance()->current_test_info();
            _path = std::filesystem::temp_directory_path() /
                    std::format("game-servers-zone-{}-{}.cfg", info->name(), ::GetCurrentProcessId());
        }

        void TearDown() override
        {
            std::error_code error;
            std::filesystem::remove(_path, error);
        }

        [[nodiscard]] ZoneConfig LoadBody(const int64_t maxBodyBytes) const
        {
            std::ofstream(_path, std::ios::binary) << std::format("packet.max_body_bytes = {}\n", maxBodyBytes);
            return LoadConfig(_path.string(), {});
        }

        std::filesystem::path _path;
    };

    constexpr auto kMin = static_cast<int64_t>(Common::kMaxFrameBodyBytes);
    constexpr auto kMax = Common::kMaxConfigBodyBytes;

    // 최소 = limit.yml 상수(1MB), 최대 = 64MB.
    TEST_F(ZoneConfigTest, BodyLimitAcceptsItsMinimumAndMaximum)
    {
        EXPECT_EQ(ZoneConfig{}.maxBodyBytes, Common::kMaxFrameBodyBytes) << "키가 없으면 상수 그대로";
        EXPECT_EQ(LoadBody(kMin).maxBodyBytes, static_cast<uint32_t>(kMin));
        EXPECT_EQ(LoadBody(kMax).maxBodyBytes, static_cast<uint32_t>(kMax));
    }

    TEST_F(ZoneConfigTest, BodyLimitOutsideItsRangeStopsStartup)
    {
        EXPECT_THROW(static_cast<void>(LoadBody(kMin - 1)), std::exception) << "상수보다 작다";
        EXPECT_THROW(static_cast<void>(LoadBody(kMax + 1)), std::exception) << "64MB 를 넘는다";
    }

    // 너무 짧은 주기는 시스템 전체 표본(수 ms)을 매번 돌려 재려는 것을 망가뜨린다.
    TEST_F(ZoneConfigTest, PerfIntervalIsOffOrBetween100And60000)
    {
        const auto load = [this](const int64_t value)
        {
            std::ofstream(_path, std::ios::binary) << std::format("intervals.perf_ms = {}\n", value);
            return LoadConfig(_path.string(), {});
        };
        EXPECT_EQ(load(0).perfInterval.count(), 0);
        EXPECT_EQ(load(100).perfInterval.count(), 100);
        EXPECT_EQ(load(60'000).perfInterval.count(), 60'000);
        EXPECT_THROW(static_cast<void>(load(1)), std::exception);
        EXPECT_THROW(static_cast<void>(load(99)), std::exception);
        EXPECT_THROW(static_cast<void>(load(60'001)), std::exception);
    }

    // 실수 키. nan 은 범위 비교를 모두 거짓으로 지나가므로 따로 막아야 한다.
    TEST_F(ZoneConfigTest, MoveBudgetKeysAreRealNumbersInRange)
    {
        const auto load = [this](const std::string_view tolerance, const std::string_view budgetSec)
        {
            std::ofstream(_path, std::ios::binary)
                << std::format("move.speed_tolerance = {}\nmove.budget_max_sec = {}\n", tolerance, budgetSec);
            return LoadConfig(_path.string(), {}).limits;
        };
        const auto limits = load("1.5", "2.25");
        EXPECT_FLOAT_EQ(limits.moveSpeedTolerance, 1.5f);
        EXPECT_FLOAT_EQ(limits.moveBudgetMaxSec, 2.25f);
        EXPECT_FLOAT_EQ(load("1", "60").moveBudgetMaxSec, 60.0f) << "정수도 된다";

        EXPECT_THROW(static_cast<void>(load("0.9", "1")), std::exception) << "1 아래면 정상 속도도 예산이 준다";
        EXPECT_THROW(static_cast<void>(load("1.2", "0.05")), std::exception);
        EXPECT_THROW(static_cast<void>(load("nan", "1")), std::exception);
        EXPECT_THROW(static_cast<void>(load("1.2", "inf")), std::exception);
        EXPECT_THROW(static_cast<void>(load("1.2x", "1")), std::exception);
    }
}
