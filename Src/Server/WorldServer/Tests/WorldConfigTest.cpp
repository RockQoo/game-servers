#include <gtest/gtest.h>

#include "App/WorldConfig.h"
#include "Server/Common/Src/ContentLimit.h"

namespace
{
    // 테스트마다 임시 폴더에 world.cfg 하나를 쓰고 끝나면 지운다(BaseTests ConfigFileTest 와 같은 모양).
    class WorldConfigTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto* const info = ::testing::UnitTest::GetInstance()->current_test_info();
            _path = std::filesystem::temp_directory_path() /
                    std::format("game-servers-world-{}-{}.cfg", info->name(), ::GetCurrentProcessId());
        }

        void TearDown() override
        {
            std::error_code error;
            std::filesystem::remove(_path, error);
        }

        [[nodiscard]] WorldConfig LoadBody(const int64_t maxBodyBytes) const
        {
            std::ofstream(_path, std::ios::binary) << std::format("packet.max_body_bytes = {}\n", maxBodyBytes);
            return LoadConfig(_path.string());
        }

        std::filesystem::path _path;
    };

    constexpr auto kMin = static_cast<int64_t>(Common::kMaxFrameBodyBytes);
    constexpr auto kMax = Common::kMaxConfigBodyBytes;

    // packet.max_body_bytes: 최소 = limit.yml 상수(1MB), 최대 = 64MB, 그 밖은 기동을 멈춘다. 리뷰 C1-05.
    TEST_F(WorldConfigTest, BodyLimitAcceptsItsMinimumAndMaximum)
    {
        EXPECT_EQ(WorldConfig{}.maxBodyBytes, Common::kMaxFrameBodyBytes) << "키가 없으면 상수 그대로";
        EXPECT_EQ(LoadBody(kMin).maxBodyBytes, static_cast<uint32_t>(kMin));
        EXPECT_EQ(LoadBody(kMax).maxBodyBytes, static_cast<uint32_t>(kMax));
    }

    TEST_F(WorldConfigTest, BodyLimitOutsideItsRangeStopsStartup)
    {
        EXPECT_THROW(static_cast<void>(LoadBody(kMin - 1)), std::exception) << "상수보다 작다";
        EXPECT_THROW(static_cast<void>(LoadBody(kMax + 1)), std::exception) << "64MB 를 넘는다";
    }
}
