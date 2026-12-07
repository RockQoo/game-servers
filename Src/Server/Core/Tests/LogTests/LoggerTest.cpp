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

    // 12-07 2차 리뷰 C1-02 재현 벤치: [Perf] 한 회차(줄 40개)를 쓰는 동안 다른 스레드(레인 역할)의 Info 한 줄이 Logger 잠금에서 얼마나 기다리나.
    // 시간을 재므로 QA 에서는 돌리지 않는다. 콘솔 비용을 보려면 **실제 콘솔 창**에서 돌린다(파이프로 받으면 콘솔 쓰기가 싸다):
    //   start "" /wait LogTests.exe --gtest_also_run_disabled_tests --gtest_filter=*ContentionBench* --gtest_output=xml:<경로>
    // 결과는 표준 출력 [ContentionBench] 줄과 xml 의 속성(RecordProperty).
    TEST_F(LoggerTest, DISABLED_PerfRoundContentionBench)
    {
        constexpr int32_t kRoundLines = 40;                       // 프로세스 1 + 스레드 약 30 + 기타·할당·레인·네트워크·존
        constexpr auto kRoundInterval = std::chrono::milliseconds(100);   // intervals.perf_ms 최소값
        constexpr auto kDuration = std::chrono::seconds(5);
        const std::string padding(180, 'x');                       // 실제 [Perf] 줄 길이(약 200~300자)

        // None = 지표 스레드 없음(바닥값), Separate = 수정 전(줄마다 Write -- 줄마다 잠금 + 콘솔), OneWrite = 회차를 문자열 하나로 모아
        // Write 한 번(콘솔 포함, 검토한 대안), Batch = 수정 후(Logger::Batch -- 모아서 잠금 한 번에 파일만).
        enum class EMode { None, Separate, OneWrite, Batch };
        const auto run = [&](const EMode mode, const std::string_view label)
        {
            std::atomic<bool> stop{false};
            std::vector<int64_t> lane;      // 레인 스레드 Info 한 줄 쓰기 시간(ns)
            std::vector<int64_t> rounds;    // 회차 하나 쓰기 시간(ns)
            std::jthread perf([&] {
                auto next = std::chrono::steady_clock::now();
                while (!stop.load())
                {
                    next += kRoundInterval;
                    std::this_thread::sleep_until(next);
                    const auto started = std::chrono::steady_clock::now();
                    switch (mode)
                    {
                    case EMode::None:
                        break;
                    case EMode::OneWrite:
                    {
                        std::string block;
                        for (int32_t index = 0; index < kRoundLines; ++index)
                        {
                            block += std::format("[Perf] 스레드 . Name : {}, Index : {}\n", padding, index);
                        }
                        Logger::Instance().Write(ELogLevel::Info, block);
                        break;
                    }
                    case EMode::Batch:
                    {
                        const Logger::Batch batch;
                        for (int32_t index = 0; index < kRoundLines; ++index)
                        {
                            LOG.Info(ELogCategory::Perf, "스레드").KV("Name", padding).KV("Index", index);
                        }
                        break;
                    }
                    case EMode::Separate:
                        for (int32_t index = 0; index < kRoundLines; ++index)
                        {
                            LOG.Info(ELogCategory::Perf, "스레드").KV("Name", padding).KV("Index", index);
                        }
                        break;
                    }
                    rounds.push_back((std::chrono::steady_clock::now() - started).count());
                }
            });
            std::jthread worker([&] {
                while (!stop.load())
                {
                    const auto started = std::chrono::steady_clock::now();
                    LOG.Info(ELogCategory::General, "유닛 사망").KV("UnitId", 1234).KV("Killer", 5678);
                    lane.push_back((std::chrono::steady_clock::now() - started).count());
                    std::this_thread::sleep_for(std::chrono::microseconds(500));
                }
            });
            std::this_thread::sleep_for(kDuration);
            stop = true;
            perf.join();
            worker.join();

            std::ranges::sort(lane);
            const auto at = [&](const double p) { return lane[std::min(lane.size() - 1, static_cast<size_t>(p * static_cast<double>(lane.size())))] / 1000; };
            const auto roundAvgUs = rounds.empty() ? 0 : std::accumulate(rounds.begin(), rounds.end(), int64_t{0}) / static_cast<int64_t>(rounds.size()) / 1000;
            const auto roundMaxUs = rounds.empty() ? 0 : *std::ranges::max_element(rounds) / 1000;
            std::printf("[ContentionBench] %s lane_n=%zu lane_p50=%lldus lane_p99=%lldus lane_p999=%lldus lane_max=%lldus round_avg=%lldus round_max=%lldus\n",
                        std::string(label).c_str(), lane.size(), at(0.50), at(0.99), at(0.999), lane.back() / 1000, roundAvgUs, roundMaxUs);
            RecordProperty(std::format("{}_lane_p50_us", label), std::to_string(at(0.50)));
            RecordProperty(std::format("{}_lane_p99_us", label), std::to_string(at(0.99)));
            RecordProperty(std::format("{}_lane_p999_us", label), std::to_string(at(0.999)));
            RecordProperty(std::format("{}_lane_max_us", label), std::to_string(lane.back() / 1000));
            RecordProperty(std::format("{}_round_avg_us", label), std::to_string(roundAvgUs));
            RecordProperty(std::format("{}_round_max_us", label), std::to_string(roundMaxUs));
        };

        run(EMode::None, "none");
        run(EMode::Separate, "separate");
        run(EMode::OneWrite, "onewrite");
        run(EMode::Batch, "batch");
    }
}
