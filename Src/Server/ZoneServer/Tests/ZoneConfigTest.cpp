#include <gtest/gtest.h>

#include "App/ZoneConfig.h"
#include "Server/Common/Src/ContentLimit.h"

namespace
{
    // 테스트마다 임시 폴더에 zone.cfg 하나를 쓰고 끝나면 지운다(BaseTests ConfigFileTest 와 같은 모양).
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

    // packet.max_body_bytes: 최소 = limit.yml 상수(1MB), 최대 = 64MB, 그 밖은 기동을 멈춘다. 리뷰 C1-05.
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

    // 리뷰 C1-11(12-07): intervals.perf_ms 는 0(끔) 또는 100~60000 이다(문서와 같게). 1~99 는 기동을 멈춘다 --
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
}
