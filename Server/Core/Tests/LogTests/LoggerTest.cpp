#include <gtest/gtest.h>

#include "Server/Core/Src/Log/Logger.h"
#include "Server/Core/Src/Log/LogProxy.h"

// Logger 는 프로세스에 하나라 이 실행 파일은 공통 main 에서 초기화하지 않고(CORE_TESTS_OWN_LOGGER) 여기서 한 번 연다.
namespace
{
    using Core::ELogLevel;
    using Core::Logger;

    class LoggerTest : public ::testing::Test
    {
    protected:
        static void SetUpTestSuite()
        {
            s_path = std::filesystem::temp_directory_path() /
                    std::format("game-servers-logtest-{}", ::GetCurrentProcessId()) / "test.log";
            std::filesystem::remove_all(s_path.parent_path());
            Logger::Instance().Initialize(s_path, ELogLevel::Info);
        }

        static void TearDownTestSuite()
        {
            std::error_code error;
            std::filesystem::remove_all(s_path.parent_path(), error);  // 파일이 열려 있으면 실패해도 그만
        }

        // 파일 내용 전체. Logger 가 쓰는 중에도 읽을 수 있게 공유 모드로 연다.
        [[nodiscard]] static std::string ReadFile()
        {
            std::ifstream file(s_path, std::ios::binary);
            return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        }

        [[nodiscard]] static std::string Unique(const std::string_view prefix)
        {
            static std::atomic<int32_t> s_counter{0};
            return std::format("{}-{}", prefix, s_counter.fetch_add(1));
        }

        static inline std::filesystem::path s_path;
    };

    TEST_F(LoggerTest, InitializeCreatesDirectoryAndFile)
    {
        EXPECT_TRUE(std::filesystem::exists(s_path));
    }

    TEST_F(LoggerTest, LevelBelowMinimumIsDisabled)
    {
        EXPECT_FALSE(Logger::Instance().IsEnabled(ELogLevel::Debug));
        EXPECT_TRUE(Logger::Instance().IsEnabled(ELogLevel::Info));
        EXPECT_TRUE(Logger::Instance().IsEnabled(ELogLevel::Error));

        const auto marker = Unique("debug-marker");
        LOG.Debug(ELogCategory::General, marker);
        Logger::Instance().Flush();
        EXPECT_EQ(ReadFile().find(marker), std::string::npos);
    }

    // 경고 이상은 바로 파일에 나간다(프로세스가 죽어도 사고 원인이 남게).
    TEST_F(LoggerTest, WarningIsFlushedImmediately)
    {
        const auto marker = Unique("warning-marker");
        LOG.Warning(ELogCategory::Network, marker);
        EXPECT_NE(ReadFile().find(marker), std::string::npos);
    }

    // Info 는 버퍼에 모였다가 나간다. Flush(크래시 덤프 뒤 afterCrash 가 부르는 것)를 부르면 파일에 있다.
    TEST_F(LoggerTest, InfoReachesFileAfterFlush)
    {
        const auto marker = Unique("info-marker");
        LOG.Info(ELogCategory::General, marker);
        Logger::Instance().Flush();
        EXPECT_NE(ReadFile().find(marker), std::string::npos);
    }

    TEST_F(LoggerTest, LineHasLevelCategoryMessageAndFields)
    {
        const auto marker = Unique("fields");
        LOG.Error(ELogCategory::Packet, marker).KV("Session", 7).KV("Name", "bot1");

        const auto content = ReadFile();
        const auto at = content.find(marker);
        ASSERT_NE(at, std::string::npos);
        const auto lineBegin = content.rfind('\n', at) + 1;
        const auto line = content.substr(lineBegin, content.find('\n', at) - lineBegin);
        EXPECT_NE(line.find("[ERROR]"), std::string::npos) << line;
        EXPECT_NE(line.find("[Packet] " + marker + " . Session : 7, Name : bot1"), std::string::npos) << line;
    }

    // 여러 스레드가 동시에 써도 줄이 섞이지 않는다(한 줄 = 한 번의 잠금).
    TEST_F(LoggerTest, ConcurrentWritersProduceWholeLines)
    {
        constexpr int32_t kThreads = 8;
        constexpr int32_t kPerThread = 200;
        const auto marker = Unique("concurrent");
        {
            std::vector<std::jthread> threads;
            for (int32_t t = 0; t < kThreads; ++t)
            {
                threads.emplace_back([&, t] {
                    for (int32_t i = 0; i < kPerThread; ++i)
                    {
                        LOG.Warning(ELogCategory::Thread, marker).KV("T", t).KV("I", i);
                    }
                });
            }
        }

        std::istringstream lines(ReadFile());
        std::string line;
        int32_t count = 0;
        while (std::getline(lines, line))
        {
            if (line.find(marker) == std::string::npos)
            {
                continue;
            }
            ++count;
            EXPECT_TRUE(line.starts_with("[")) << line;
            EXPECT_NE(line.find(" . T : "), std::string::npos) << line;
            EXPECT_EQ(std::ranges::count(line, '['), 3) << "다른 줄이 끼어들었다: " << line;
        }
        EXPECT_EQ(count, kThreads * kPerThread);
    }
}
