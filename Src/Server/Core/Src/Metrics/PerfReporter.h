#pragma once

#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Metrics/ProcessSampler.h"
#include "Server/Core/Src/Network/TrafficStats.h"

namespace Core
{
    // 지표 주기(intervals.perf_ms)가 켜졌을 때 받는 범위(0 = 끔). 너무 짧으면 회차마다 시스템 전체 표본(수 ms)·히스토그램 비우기·
    // 줄 수십 개가 돌아 재려는 것을 계측이 직접 망가뜨린다(12-07 리뷰 C1-11). Scripts/perf.ps1 -PerfMs 도 같은 범위다.
    inline constexpr std::chrono::milliseconds kMinPerfInterval{100};
    inline constexpr std::chrono::milliseconds kMaxPerfInterval{60'000};

    // Core 가 가진 부하 지표 계수기(할당 자리·송수신·레인 바쁜 시간과 깨어남)를 한 번에 켜거나 끈다. 서버가 뜰 때 한 번,
    // **레인·io 스레드를 띄우기 전에** 부른다(레인은 시작할 때 켜짐 표시를 읽는다). 꺼져 있으면 모두 relaxed 읽기 + 분기 하나다.
    // countAllocs = perf.count_allocs(꺼도 나머지는 센다 -- 할당 계수기 자체의 비용을 빼고 잴 때).
    void EnablePerfMetrics(const bool enabled, const bool countAllocs) noexcept;

    // 프로세스 단위 부하 지표(intervals.perf_ms, 기본 꺼짐)를 주기마다 남긴다.
    //
    //   [Perf] 프로세스  CpuPct(100 = 한 코어) PrivateMB Threads CtxSw(문맥 전환) RecvFrames CtxPerPacket(문맥 전환 / 받은 패킷)
    //   [Perf] 스레드    이름 붙은 스레드마다(레인·io·Perf) Name CpuPct CtxSw, 이름 없는 스레드(ODBC·OS 스레드풀 등)는 Name=기타 한 줄로 합친다
    //   [Perf] 할당      자리마다 초당 통과 수(AllocCounters, 켰을 때만 0 이 아니다)
    //
    // **자기 스레드("Perf")에서 돈다**(12-07 리뷰 C1-12). 시스템 전체 표본(수 ms)과 줄 만들기가 OS 스레드풀(이름 없음 = 기타)에서 돌면
    // 빈 서버에서 계측 비용이 '기타'와 프로세스 CPU 에 섞여 떼어낼 수 없다 -- 이름 붙은 스레드 하나라 [Perf] 스레드 줄에 따로 보인다.
    // 주기마다 앱이 준 콜백(레인·네트워크·서버 고유 줄)에 **실제 경과 시간**을 넘긴다(비율의 분모, 리뷰 C1-06) -- 설정 주기는 첫 회차,
    // 앞 회차가 오래 걸린 경우, 깨어남 지연에서 실제 간격과 다르다. 회차 끝에 로그를 비운다(LOG.Flush) -- 강제 종료돼도 끝난 회차의
    // 줄은 파일에 온전히 남는다(리뷰 C1-08, Info 줄은 평소 버퍼에 모였다가 나간다).
    class PerfReporter final
    {
    public:
        using Callback = std::function<void(std::chrono::nanoseconds elapsed)>;

        PerfReporter();
        ~PerfReporter();

        PerfReporter(const PerfReporter&) = delete;
        PerfReporter& operator=(const PerfReporter&) = delete;

        // interval 마다(앞 회차가 늦었으면 따라잡지 않고 다음 박자부터) Log() 다음에 callback(앞 회차 뒤로 실제 흐른 시간)을 부른다.
        void Start(const std::chrono::milliseconds interval, Callback callback);

        // 도는 회차가 끝날 때까지 기다리고 스레드를 끝낸다. 여러 번 불러도 된다(소멸자도 부른다).
        void Stop();

        // 프로세스·스레드·할당 줄을 한 번 남긴다(Start 의 스레드가 부른다. 테스트는 직접 부른다 -- 앞 표본을 들고 있어 한 스레드에서만).
        void Log();

    private:
        void Run(std::chrono::milliseconds interval, Callback callback);

        ProcessSampler _sampler;
        ProcessSample _last;
        TrafficStats::Totals _lastTraffic{};

        std::mutex _mutex;
        std::condition_variable _wake;
        bool _stopping{false};
        std::thread _thread;
    };
}
