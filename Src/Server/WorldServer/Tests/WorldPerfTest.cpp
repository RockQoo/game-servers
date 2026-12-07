#include <gtest/gtest.h>

#include "App/WorldPerf.h"

// World 부하 지표(WorldPerf, 12-07 리뷰 C1-13): 여러 BASIC 레인이 동시에 더한 릴레이 수·바이트와 DB 집계가 [Perf] 월드 줄에 그대로
// 나오고, 읽으면 비워진다. 꺼져 있으면 세지 않는다.
namespace
{
    using namespace std::chrono_literals;

    // [Perf] 줄은 Info 다. 테스트 main 은 경고 이상만 남기므로(TestMain.cpp) 줄을 읽는 동안만 Info 를 켠다.
    struct InfoLogGuard
    {
        InfoLogGuard() { Core::Logger::Instance().Initialize({}, Core::ELogLevel::Info); }
        ~InfoLogGuard() { Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning); }

        InfoLogGuard(const InfoLogGuard&) = delete;
        InfoLogGuard& operator=(const InfoLogGuard&) = delete;
        InfoLogGuard(InfoLogGuard&&) = delete;
        InfoLogGuard& operator=(InfoLogGuard&&) = delete;
    };

    [[nodiscard]] std::string Field(const std::string& line, const std::string& key)
    {
        const auto marker = key + " : ";
        const auto at = line.find(marker);
        if (at == std::string::npos)
        {
            return {};
        }
        const auto begin = at + marker.size();
        const auto end = line.find_first_of(",\r\n", begin);
        return line.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    }

    [[nodiscard]] std::string LogLine()
    {
        const InfoLogGuard info;
        testing::internal::CaptureStdout();
        WorldPerf::Instance().LogAndReset();
        return testing::internal::GetCapturedStdout();
    }

    TEST(WorldPerfTest, RelaysFromManyLanesAndDbTotalsAreLoggedAndReset)
    {
        auto& perf = WorldPerf::Instance();
        perf.SetEnabled(true);
        static_cast<void>(LogLine());

        constexpr int kThreads = 8;
        constexpr int kPerThread = 1'000;
        std::vector<std::thread> threads;
        for (int index = 0; index < kThreads; ++index)
        {
            threads.emplace_back([&perf] {
                for (int count = 0; count < kPerThread; ++count)
                {
                    perf.AddRelay(10);
                }
            });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }
        perf.AddDbExecute(2ms, 3, true, true);
        perf.AddDbExecute(4ms, 1, false, false);

        const auto line = LogLine();
        EXPECT_EQ(Field(line, "Relays"), std::to_string(kThreads * kPerThread)) << line;
        EXPECT_EQ(Field(line, "RelayBytes"), std::to_string(kThreads * kPerThread * 10));
        EXPECT_EQ(Field(line, "DbExec"), "2");
        EXPECT_EQ(Field(line, "DbTx"), "1");
        EXPECT_EQ(Field(line, "DbSp"), "4");
        EXPECT_EQ(Field(line, "DbFail"), "1");

        const auto next = LogLine();
        EXPECT_EQ(Field(next, "Relays"), "0") << "읽은 값은 비운다";
        EXPECT_EQ(Field(next, "DbExec"), "0");

        perf.SetEnabled(false);
        perf.AddRelay(10);
        EXPECT_EQ(Field(LogLine(), "Relays"), "0") << "꺼지면 세지 않는다";
    }
}
