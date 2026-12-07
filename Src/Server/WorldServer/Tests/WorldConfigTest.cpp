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

        // 설정 본문을 그대로 써서 읽는다.
        [[nodiscard]] WorldConfig LoadText(const std::string& text) const
        {
            std::ofstream(_path, std::ios::binary) << text;
            return LoadConfig(_path.string());
        }

        std::filesystem::path _path;
    };

    // keepalive.*: 무패킷 시간 초과(기본 13초, 검사 1초). timeout 0 = 끈다, 범위 밖은 기동을 멈춘다.
    TEST_F(WorldConfigTest, KeepAliveDefaultsAndRange)
    {
        EXPECT_EQ(WorldConfig{}.keepAlive.timeout, std::chrono::milliseconds{13000});
        EXPECT_EQ(WorldConfig{}.keepAlive.checkInterval, std::chrono::milliseconds{1000});

        const auto loaded = LoadText("keepalive.timeout_ms = 20000\nkeepalive.check_interval_ms = 250\n");
        EXPECT_EQ(loaded.keepAlive.timeout, std::chrono::milliseconds{20000});
        EXPECT_EQ(loaded.keepAlive.checkInterval, std::chrono::milliseconds{250});
        EXPECT_EQ(LoadText("keepalive.timeout_ms = 0\n").keepAlive.timeout, std::chrono::milliseconds::zero()) << "0 = 끈다";

        EXPECT_THROW(static_cast<void>(LoadText("keepalive.timeout_ms = -1\n")), std::exception);
        EXPECT_THROW(static_cast<void>(LoadText("keepalive.timeout_ms = 3600001\n")), std::exception);
        EXPECT_THROW(static_cast<void>(LoadText("keepalive.check_interval_ms = 99\n")), std::exception);
    }

    // keepalive.timeout_ms 는 0(끔)이거나 존 안 ping 주기(ping.yml ZonePingIntervalMs)의 두 배 + 1초 이상이어야 한다(리뷰 C1-03, 2차 리뷰 C1-03).
    // 그보다 짧으면 서 있는 정상 클라이언트가 ping 하나만 늦어도 끊긴다(리뷰 재현: 8000 → 조용한 봇이 drop). 어기면 기동을 멈춘다.
    // 두 배 딱 맞춤(10000)은 판정이 '>=' 라 ping 하나가 빠지고 다음 것이 조금이라도 늦으면 끊는다 -- Gateway 하한처럼 1초 여유를 더한다.
    TEST_F(WorldConfigTest, KeepAliveTimeoutIsZeroOrAtLeastTwoZonePingsPlusASecond)
    {
        constexpr int64_t kTwoZonePingsMs = 2 * Common::kZonePingIntervalMs;
        constexpr int64_t kMinTimeoutMs = kTwoZonePingsMs + 1000;
        EXPECT_EQ(kMinKeepAliveTimeout.count(), kMinTimeoutMs) << "최소는 존 ping 주기의 두 배 + 1초";
        EXPECT_GE(KeepAliveSettings{}.timeout, kMinKeepAliveTimeout) << "기본값도 최소 이상";

        EXPECT_EQ(LoadText(std::format("keepalive.timeout_ms = {}\n", kMinTimeoutMs)).keepAlive.timeout,
                  std::chrono::milliseconds{kMinTimeoutMs});
        EXPECT_EQ(LoadText("keepalive.timeout_ms = 0\n").keepAlive.timeout, std::chrono::milliseconds::zero()) << "0 = 끈다";

        EXPECT_THROW(static_cast<void>(LoadText(std::format("keepalive.timeout_ms = {}\n", kMinTimeoutMs - 1))), std::exception)
            << "최소보다 1ms 짧다";
        EXPECT_THROW(static_cast<void>(LoadText(std::format("keepalive.timeout_ms = {}\n", kTwoZonePingsMs))), std::exception)
            << "두 배 딱 맞춤은 여유가 없다(2차 리뷰 재현 값)";
        EXPECT_THROW(static_cast<void>(LoadText("keepalive.timeout_ms = 8000\n")), std::exception) << "리뷰 재현 값";
        EXPECT_THROW(static_cast<void>(LoadText("keepalive.timeout_ms = 1\n")), std::exception);
    }

    // 검사 주기는 timeout 보다 길 수 없다 -- 끊기는 시각이 timeout ~ timeout + 주기라 주기가 더 길면 timeout 의 두 배 넘게 늦는다.
    // 끈 설정(timeout 0)이면 검사 타이머를 걸지 않으므로 보지 않는다.
    TEST_F(WorldConfigTest, KeepAliveCheckIntervalMustNotExceedTheTimeout)
    {
        const auto equal = LoadText("keepalive.timeout_ms = 20000\nkeepalive.check_interval_ms = 20000\n");
        EXPECT_EQ(equal.keepAlive.checkInterval, std::chrono::milliseconds{20000});
        EXPECT_THROW(static_cast<void>(LoadText("keepalive.timeout_ms = 20000\nkeepalive.check_interval_ms = 20001\n")),
                     std::exception);
        EXPECT_EQ(LoadText("keepalive.timeout_ms = 0\nkeepalive.check_interval_ms = 60000\n").keepAlive.checkInterval,
                  std::chrono::milliseconds{60000}) << "끈 설정이면 주기는 보지 않는다";
    }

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
