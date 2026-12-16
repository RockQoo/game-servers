#pragma once

#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Metrics/ProcessSampler.h"
#include "Server/Core/Src/Network/TrafficStats.h"

namespace Core
{
    // 하한: 너무 짧으면 회차마다 시스템 표본(수 ms)·줄 수십 개가 돌아 계측이 재려는 것을 망가뜨린다.
    // Scripts/perf.ps1 -PerfMs 도 같은 범위다.
    inline constexpr std::chrono::milliseconds kMinPerfInterval{100};
    inline constexpr std::chrono::milliseconds kMaxPerfInterval{60'000};

    // 레인·io 스레드를 띄우기 전에 부른다(레인은 시작할 때 켜짐 표시를 한 번만 읽는다).
    // shouldCountAllocs 를 꺼도 나머지는 센다(할당 계수기 자체의 비용을 빼고 잴 때).
    void EnablePerfMetrics(const bool isEnabled, const bool shouldCountAllocs) noexcept;

    // [Perf] 프로세스·스레드·할당 줄을 주기마다 남긴다. 자기 스레드("Perf")에서 돈다: OS 스레드풀에서 돌면 계측 비용이 '기타'에 섞인다.
    // 콜백에는 설정 주기가 아니라 실제 경과 시간(두 프로세스 표본 시각 차이)을 넘겨 모든 줄이 같은 분모를 쓴다.
    // 첫 회차와 예외 다음 회차는 기준점 회차로 돌고 줄을 버린다(기동 몫·못 읽은 계수기가 한 회차에 섞이지 않게).
    // 콜백은 기준점 회차인지 모르니 평소처럼 비우며 읽으면 된다.
    // 회차 줄은 Logger::Batch 로 파일에만 쓴다(줄마다 잠금 + 콘솔이면 같은 잠금을 쓰는 레인이 기다린다).
    // 회차 예외는 줄을 버리고 Error 한 줄 뒤 다음 회차로 간다(관측 기능이 서버를 terminate 하지 않게). 자세히: Docs/perf-metrics.html
    class PerfReporter final
    {
    public:
        using UPtr = std::unique_ptr<PerfReporter>;
        using Callback = std::function<void(std::chrono::nanoseconds elapsed)>;

        PerfReporter();
        ~PerfReporter();

        PerfReporter(const PerfReporter&) = delete;
        PerfReporter& operator=(const PerfReporter&) = delete;

        // 앞 회차가 늦었으면 따라잡지 않고 다음 박자부터. Stop 뒤 다시 불러도 된다.
        void Start(const std::chrono::milliseconds interval, Callback callback);

        // 여러 번 불러도 된다(소멸자도 부른다).
        void Stop();

    private:
        void Run(std::chrono::milliseconds interval, const Callback& callback);

        // shouldReport = false 면 기준점 회차. 예외를 삼키고 false 를 돌려준다(다음 회차를 기준점으로).
        bool TryRunRound(const Callback& callback, bool shouldReport) noexcept;

        // 지표 스레드 하나만 부른다.
        [[nodiscard]] std::chrono::nanoseconds Log();

        ProcessSampler _sampler;
        ProcessSample _last;
        TrafficStats::Totals _lastTraffic{};

        std::mutex _mutex;
        std::condition_variable _wake;
        bool _isStopping{false};
        std::thread _thread;
    };
}
