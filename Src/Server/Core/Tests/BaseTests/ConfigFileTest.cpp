#include <gtest/gtest.h>

#include "Server/Core/Src/Base/ConfigFile.h"
#include "Server/Core/Src/Base/CoreException.h"

namespace
{
    using Core::ConfigFile;
    using Core::CoreException;
    using Core::ECoreErrorCode;

    // 테스트마다 임시 폴더에 설정 파일 하나를 쓰고 끝나면 지운다.
    class ConfigFileTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            const auto* const info = ::testing::UnitTest::GetInstance()->current_test_info();
            _path = std::filesystem::temp_directory_path() /
                    std::format("game-servers-config-{}-{}.cfg", info->name(), ::GetCurrentProcessId());
        }

        void TearDown() override
        {
            std::error_code error;
            std::filesystem::remove(_path, error);
        }

        [[nodiscard]] ConfigFile Write(const std::string_view text) const
        {
            std::ofstream(_path, std::ios::binary) << text;
            return ConfigFile::Load(_path.string());
        }

        std::filesystem::path _path;
    };

    TEST_F(ConfigFileTest, MissingFileIsNotLoadedAndUsesFallbacks)
    {
        const auto config = ConfigFile::Load((_path.string() + ".missing"));
        EXPECT_FALSE(config.IsLoaded());
        EXPECT_EQ(config.GetString("host", "127.0.0.1"), "127.0.0.1");
        EXPECT_EQ(config.GetPort("port", 7000), 7000);
    }

    TEST_F(ConfigFileTest, ParsesKeysValuesCommentsAndWhitespace)
    {
        const auto config = Write(
            "\xEF\xBB\xBF# 맨 앞 BOM 과 주석 줄\r\n"
            "host = 10.0.0.1   # 줄 끝 주석\r\n"
            "\r\n"
            "  port=7100\r\n"
            "name = a#b\r\n"  // 앞에 공백 없는 # 는 값의 일부
            "workers = 4\n"
            "interval = 250\n");

        ASSERT_TRUE(config.IsLoaded());
        EXPECT_EQ(config.GetString("host", ""), "10.0.0.1");
        EXPECT_EQ(config.GetPort("port", 1), 7100);
        EXPECT_EQ(config.GetString("name", ""), "a#b");
        EXPECT_EQ(config.GetSize("workers", 1), 4u);
        EXPECT_EQ(config.GetMilliseconds("interval", std::chrono::milliseconds{1}), std::chrono::milliseconds{250});
        EXPECT_EQ(config.GetMicroseconds("missing", std::chrono::microseconds{9}), std::chrono::microseconds{9});
    }

    TEST_F(ConfigFileTest, LineWithoutEqualsThrows)
    {
        try
        {
            static_cast<void>(Write("host 10.0.0.1\n"));
            FAIL() << "예외가 나야 한다";
        }
        catch (const CoreException& ex)
        {
            EXPECT_EQ(ex.Code(), ECoreErrorCode::InvalidArgument);
            EXPECT_NE(std::string(ex.what()).find("(1)"), std::string::npos) << "줄 번호가 메시지에 있어야 한다";
        }
    }

    TEST_F(ConfigFileTest, EmptyKeyThrows)
    {
        EXPECT_THROW(static_cast<void>(Write(" = 3\n")), CoreException);
    }

    // 값이 틀리면 조용히 기본값으로 가지 않고 기동을 멈춘다(오타 난 설정으로 엉뚱하게 뜨는 것보다 낫다).
    TEST_F(ConfigFileTest, NonIntegerOrOutOfRangeValueThrows)
    {
        const auto config = Write("port = 70000\nworkers = four\nzero = 0\nneg = -1\n");
        EXPECT_THROW(static_cast<void>(config.GetPort("port", 1)), CoreException);
        EXPECT_THROW(static_cast<void>(config.GetSize("workers", 1)), CoreException);
        EXPECT_THROW(static_cast<void>(config.GetPort("zero", 1)), CoreException) << "포트 0 은 범위 밖";
        EXPECT_THROW(static_cast<void>(config.GetMilliseconds("neg", std::chrono::milliseconds{1})), CoreException);
    }

    TEST_F(ConfigFileTest, LaterDuplicateKeyWins)
    {
        const auto config = Write("port = 1\nport = 2\n");
        EXPECT_EQ(config.GetPort("port", 9), 2);
    }

    // 0(끔) 또는 [최소, 최대]인 주기(12-07 리뷰 C1-11). 1 ~ 최소-1 과 최대 초과는 던지고, 키가 없으면 기본값.
    TEST_F(ConfigFileTest, MillisecondsOrOffAcceptsZeroOrTheRange)
    {
        using std::chrono::milliseconds;
        const auto config = Write("off = 0\nlow = 100\nhigh = 60000\ntiny = 1\nbelow = 99\nover = 60001\n");
        constexpr milliseconds kMin{100};
        constexpr milliseconds kMax{60'000};
        EXPECT_EQ(config.GetMillisecondsOrOff("off", milliseconds{5}, kMin, kMax), milliseconds{0});
        EXPECT_EQ(config.GetMillisecondsOrOff("low", milliseconds{5}, kMin, kMax), kMin);
        EXPECT_EQ(config.GetMillisecondsOrOff("high", milliseconds{5}, kMin, kMax), kMax);
        EXPECT_EQ(config.GetMillisecondsOrOff("missing", milliseconds{5}, kMin, kMax), milliseconds{5});
        EXPECT_THROW(static_cast<void>(config.GetMillisecondsOrOff("tiny", milliseconds{0}, kMin, kMax)), CoreException);
        EXPECT_THROW(static_cast<void>(config.GetMillisecondsOrOff("below", milliseconds{0}, kMin, kMax)), CoreException);
        EXPECT_THROW(static_cast<void>(config.GetMillisecondsOrOff("over", milliseconds{0}, kMin, kMax)), CoreException);
    }
}
