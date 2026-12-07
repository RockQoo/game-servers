#include <gtest/gtest.h>

#include "Server/Core/Src/Metrics/PerfReporter.h"

// 지표 스레드(PerfReporter::Start, 12-07 리뷰 C1-06·C1-12): 자기 이름("Perf")이 붙은 스레드에서 돌고, 콜백에 앞 회차 뒤로 실제 흐른
// 시간을 넘긴다(앞 회차가 오래 걸리면 다음 간격은 설정 주기보다 길다). 첫 콜백은 Start 하자마자 도는 기준점 회차다(2차 리뷰 C1-01).
namespace
{
    using namespace std::chrono_literals;

    TEST(PerfReporterTest, RunsOnANamedThreadAndPassesTheRealElapsedTime)
    {
        std::mutex mutex;
        std::vector<std::chrono::nanoseconds> elapsed;
        std::atomic<uint32_t> perfThreadId{0};
        Core::PerfReporter reporter;
        reporter.Start(100ms, [&](const std::chrono::nanoseconds sinceLast) {
            size_t count = 0;
            {
                const std::lock_guard lock(mutex);
                elapsed.push_back(sinceLast);
                count = elapsed.size();
            }
            perfThreadId = ::GetCurrentThreadId();
            if (count == 2)
            {
                std::this_thread::sleep_for(250ms);   // 기준점 다음 첫 회차가 오래 걸린다
            }
        });

        const auto deadline = std::chrono::steady_clock::now() + 5s;
        for (;;)
        {
            {
                const std::lock_guard lock(mutex);
                if (elapsed.size() >= 4 || std::chrono::steady_clock::now() > deadline)
                {
                    break;
                }
            }
            std::this_thread::sleep_for(5ms);
        }
        Core::ProcessSampler sampler;
        const auto sample = sampler.Sample();   // 지표 스레드가 살아 있을 때
        reporter.Stop();

        const std::lock_guard lock(mutex);
        ASSERT_GE(elapsed.size(), 4u);
        EXPECT_GE(elapsed[1], 90ms);
        EXPECT_LT(elapsed[1], 200ms);
        EXPECT_GE(elapsed[2], 240ms) << "앞 회차가 250ms 걸렸으면 다음 간격은 설정 주기(100ms)가 아니라 그만큼이다";

        const auto found = std::ranges::find(sample.threads, perfThreadId.load(), &Core::ThreadSample::threadId);
        ASSERT_NE(found, sample.threads.end());
        EXPECT_EQ(found->name, "Perf");
    }

    TEST(PerfReporterTest, StopReturnsPromptlyAndTwiceIsFine)
    {
        Core::PerfReporter reporter;
        std::atomic<int> calls{0};
        reporter.Start(60'000ms, [&](std::chrono::nanoseconds) { ++calls; });
        const auto started = std::chrono::steady_clock::now();
        reporter.Stop();
        reporter.Stop();
        EXPECT_LT(std::chrono::steady_clock::now() - started, 1s) << "긴 주기를 기다리지 않고 바로 끝난다";
        EXPECT_LE(calls.load(), 1) << "기준점 회차 말고는 돌지 않았다";
    }
}

// 12-07 2차 리뷰 재현(C1-01·C1-05·C1-06·C1-09).
namespace
{
    using namespace std::chrono_literals;

    // [Perf] 회차 줄은 파일에만 간다(Logger::Batch). 테스트 main 은 파일 없이 경고 이상만 남기므로(TestMain.cpp) 줄을 읽는 동안만
    // 임시 파일을 열고 Info 를 켠다.
    class PerfLogFile final
    {
    public:
        PerfLogFile()
            : _path(std::filesystem::temp_directory_path() / std::format("game-servers-perftest-{}", ::GetCurrentProcessId()) / "perf.log")
        {
            std::error_code error;
            std::filesystem::remove(_path, error);
            Core::Logger::Instance().Initialize(_path, Core::ELogLevel::Info);
        }

        ~PerfLogFile()
        {
            Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning);
            std::error_code error;
            std::filesystem::remove_all(_path.parent_path(), error);
        }

        PerfLogFile(const PerfLogFile&) = delete;
        PerfLogFile& operator=(const PerfLogFile&) = delete;
        PerfLogFile(PerfLogFile&&) = delete;
        PerfLogFile& operator=(PerfLogFile&&) = delete;

        [[nodiscard]] std::string Read() const
        {
            Core::Logger::Instance().Flush();
            std::ifstream file(_path, std::ios::binary);
            return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        }

    private:
        std::filesystem::path _path;
    };

    // "Key : 값" 의 값. 없으면 빈 문자열.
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

    // 출력에서 "[Perf] <message>" 줄만 차례대로.
    [[nodiscard]] std::vector<std::string> PerfLines(const std::string& output, const std::string_view message)
    {
        std::vector<std::string> lines;
        std::istringstream stream(output);
        std::string line;
        const auto marker = std::format("[Perf] {}", message);
        while (std::getline(stream, line))
        {
            if (line.find(marker) != std::string::npos)
            {
                lines.push_back(line);
            }
        }
        return lines;
    }

    // calls 가 count 에 이를 때까지(최대 5초) 기다린다.
    void WaitForCalls(const std::atomic<int>& calls, const int count)
    {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (calls.load() < count && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(5ms);
        }
    }

    // C1-01: Start 전에 쌓인 값(서버 기동 몫 -- 몬스터 배치 할당, 레인 시작 뒤 누적)이 첫 [Perf] 회차에 섞이지 않는다.
    // 수정 전: 첫 '할당' 줄 Entity 가 1,000,000 / 약 0.1초 = 약 1천만, 첫 콜백이 꺼낸 값이 1,000,000.
    TEST(PerfReporterFirstRoundTest, FirstRoundExcludesWhatAccumulatedBeforeStart)
    {
        auto& allocs = Core::AllocCounters::Instance();
        allocs.SetEnabled(true);
        static_cast<void>(allocs.Take());
        Core::StripedCounters<1> appCounter;   // 앱 콜백이 비우며 읽는 계수기(ProducerHolder·ZonePerf 역할)
        appCounter.SetEnabled(true);

        std::string output;
        {
            const PerfLogFile log;
            allocs.Add(Core::EAllocSite::Entity, 1'000'000);
            appCounter.Add(0, 1'000'000);
            std::atomic<int> calls{0};
            {
                Core::PerfReporter reporter;
                reporter.Start(100ms, [&](std::chrono::nanoseconds) {
                    LOG.Info(ELogCategory::Perf, "앱").KV("Taken", appCounter.Take()[0]);
                    ++calls;
                });
                WaitForCalls(calls, 3);
                reporter.Stop();
            }
            output = log.Read();
        }
        allocs.SetEnabled(false);

        const auto allocLines = PerfLines(output, "할당");
        const auto appLines = PerfLines(output, "앱");
        ASSERT_FALSE(allocLines.empty()) << output;
        ASSERT_FALSE(appLines.empty()) << output;
        EXPECT_EQ(Field(allocLines.front(), "Entity"), "0") << "Start 전 할당이 첫 회차에 섞였다: " << allocLines.front();
        EXPECT_EQ(Field(appLines.front(), "Taken"), "0") << "Start 전 앱 계수기가 첫 회차에 섞였다: " << appLines.front();
    }

    // C1-01(d): 한 회차의 모든 줄이 같은 경과 시간을 분모로 쓴다 -- '할당' 줄의 초당 값 = 그 회차 콜백이 받은 elapsed 로 나눈 값.
    // 콜백마다 할당 X 번을 더하면 다음 회차 '할당' 줄에 X / elapsed(그 회차) 가 나와야 한다. 수정 전에는 할당 줄이 표본 시각 차이를,
    // 콜백이 Run 의 시각 차이를 써서 값이 어긋났다.
    TEST(PerfReporterFirstRoundTest, AllocationRateUsesTheSameElapsedAsTheCallback)
    {
        constexpr uint64_t kPerRound = 1'000'000'000;
        auto& allocs = Core::AllocCounters::Instance();
        allocs.SetEnabled(true);
        static_cast<void>(allocs.Take());

        std::string output;
        {
            const PerfLogFile log;
            std::atomic<int> calls{0};
            {
                Core::PerfReporter reporter;
                reporter.Start(100ms, [&](const std::chrono::nanoseconds elapsed) {
                    LOG.Info(ELogCategory::Perf, "경과").KV("Ns", elapsed.count());
                    allocs.Add(Core::EAllocSite::Entity, kPerRound);   // 다음 회차 '할당' 줄에 나온다
                    ++calls;
                });
                WaitForCalls(calls, 5);
                reporter.Stop();
            }
            output = log.Read();
        }
        allocs.SetEnabled(false);
        static_cast<void>(allocs.Take());

        // 회차 = '할당' 줄 다음에 오는 '경과' 줄.
        std::istringstream stream(output);
        std::string line;
        std::string pendingAlloc;
        int checked = 0;
        while (std::getline(stream, line))
        {
            if (line.find("[Perf] 할당") != std::string::npos)
            {
                pendingAlloc = line;
            }
            else if (line.find("[Perf] 경과") != std::string::npos && !pendingAlloc.empty())
            {
                const auto entity = std::stoll(Field(pendingAlloc, "Entity"));
                const auto ns = std::stoll(Field(line, "Ns"));
                if (entity > 0)
                {
                    const double seconds = std::max(static_cast<double>(ns) / 1e9, 1e-3);
                    EXPECT_EQ(entity, std::llround(static_cast<double>(kPerRound) / seconds))
                        << "할당 줄과 콜백의 분모가 다르다: " << pendingAlloc << " / " << line;
                    ++checked;
                }
                pendingAlloc.clear();
            }
        }
        EXPECT_GE(checked, 2) << output;
    }

    // C1-05: Stop 뒤 Start 를 다시 부르면 다시 돈다(기준점 + 회차 둘 = 콜백 3번). 수정 전에는 _stopping 이 그대로라 새 스레드가 바로 끝났다(콜백 0번).
    TEST(PerfReporterRestartTest, StartAfterStopRunsAgain)
    {
        Core::PerfReporter reporter;
        std::atomic<int> calls{0};
        reporter.Start(50ms, [&](std::chrono::nanoseconds) { ++calls; });
        reporter.Stop();
        calls = 0;
        reporter.Start(50ms, [&](std::chrono::nanoseconds) { ++calls; });
        WaitForCalls(calls, 3);
        reporter.Stop();
        EXPECT_GE(calls.load(), 3) << "다시 Start 한 스레드가 회차를 돌지 않았다";
    }

    // C1-06: 회차 안에서 예외가 나도 프로세스가 살아 있고(std::terminate 아님) 다음 회차가 돈다. 수정 전에는 이 테스트에서 실행 파일이 죽었다.
    TEST(PerfReporterExceptionTest, ThrowingCallbackDoesNotKillTheProcessAndNextRoundRuns)
    {
        Core::PerfReporter reporter;
        std::atomic<int> calls{0};
        reporter.Start(50ms, [&](std::chrono::nanoseconds) {
            ++calls;
            throw std::runtime_error("콜백 예외(테스트)");
        });
        WaitForCalls(calls, 3);
        reporter.Stop();
        EXPECT_GE(calls.load(), 3);
    }

    // C1-06: 예외가 난 회차의 줄은 반쪽으로 남기지 않고(같은 회차의 '프로세스' 줄도 버린다) 다음 정상 회차는 온전히 남는다.
    TEST(PerfReporterExceptionTest, ThrowingRoundLeavesNoHalfRoundAndLaterRoundsAreWhole)
    {
        std::string output;
        {
            const PerfLogFile log;
            std::atomic<int> calls{0};
            {
                Core::PerfReporter reporter;
                reporter.Start(50ms, [&](std::chrono::nanoseconds) {
                    const auto call = ++calls;
                    LOG.Info(ELogCategory::Perf, "앱").KV("Call", call);
                    if (call == 2)
                    {
                        throw std::runtime_error("콜백 예외(테스트)");
                    }
                });
                WaitForCalls(calls, 5);   // 기준점·예외·예외 뒤 기준점 다음 회차가 둘 이상
                reporter.Stop();
            }
            output = log.Read();
        }
        const auto processLines = PerfLines(output, "프로세스");
        const auto appLines = PerfLines(output, "앱");
        ASSERT_GE(appLines.size(), 2u) << output;
        EXPECT_EQ(processLines.size(), appLines.size()) << "회차마다 프로세스 줄과 앱 줄이 짝으로 남는다";
        EXPECT_EQ(Field(appLines.front(), "Call"), "4") << "기준점(1)·예외 회차(2)·그 뒤 기준점 회차(3, 3차 리뷰 C1-03)의 줄은 남지 않는다";
        EXPECT_NE(output.find("지표 회차 예외"), std::string::npos) << output;
    }
}

// 12-07 3차 리뷰 C1-03 재현: 회차 중간에 예외가 나면 그 회차에 아직 안 읽은 계수기가 남는다. 다음 회차가 그것을 한 회차 분모로
// 내면 두 회차 몫(약 2배)이 된다 -- 예외 다음 회차는 기준점처럼 돌려(남은 몫을 털고 줄은 버린다) 그 뒤 줄부터 한 회차 몫이어야 한다.
// 계수기는 회차마다 같은 양(kPerRound)이 쌓인다고 본다(콜백 앞에서 더한다). 수정 전: 3회차 줄 Taken = 2 * kPerRound.
namespace
{
    using namespace std::chrono_literals;

    TEST(PerfReporterExceptionTest, CounterLeftUnreadByAThrowingRoundIsNotDoubledInTheNextLine)
    {
        constexpr int64_t kPerRound = 1000;
        std::string output;
        {
            const PerfLogFile log;
            std::atomic<int64_t> pending{0};   // 앱이 비우며 읽는 계수기(ZonePerf 단계 시간·Kills 역할)
            std::atomic<int> calls{0};
            {
                Core::PerfReporter reporter;
                reporter.Start(50ms, [&](std::chrono::nanoseconds) {
                    pending += kPerRound;      // 이 회차 동안 쌓인 몫
                    const auto call = ++calls;
                    if (call == 2)
                    {
                        throw std::runtime_error("계수기를 읽기 전 예외(테스트)");
                    }
                    LOG.Info(ELogCategory::Perf, "앱").KV("Call", call).KV("Taken", pending.exchange(0));
                });
                WaitForCalls(calls, 6);
                reporter.Stop();
            }
            output = log.Read();
        }
        const auto appLines = PerfLines(output, "앱");
        ASSERT_GE(appLines.size(), 2u) << output;
        for (const auto& line : appLines)
        {
            EXPECT_EQ(Field(line, "Taken"), std::to_string(kPerRound)) << "예외 회차가 못 읽은 몫이 다음 줄에 섞였다: " << line;
        }
        EXPECT_EQ(Field(appLines.front(), "Call"), "4") << "기준점(1)·예외 회차(2)·그 뒤 기준점 회차(3)의 줄은 남지 않는다";
    }
}
