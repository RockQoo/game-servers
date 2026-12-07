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
    // 앞 회차가 오래 걸린 경우, 깨어남 지연에서 실제 간격과 다르다. 경과 시간은 앞 회차와 이번 회차의 프로세스 표본 시각 차이 하나다 --
    // 프로세스·스레드·할당 줄과 콜백 줄이 같은 분모를 쓴다(12-07 2차 리뷰 C1-01).
    //
    // **첫 회차 전에 기준점 회차를 한 번 돈다**(2차 리뷰 C1-01): Start 하자마자 Log() + 콜백을 한 번 부르고 그 줄은 버린다. 계수기를
    // 비우며 읽는 쪽(할당 계수기, 레인 활동·히스토그램, 존 계수기, 송신 최고치)이 기동 몫(몬스터 배치 할당, 레인 시작 뒤 누적 등)을 여기서
    // 털어 내므로 첫 [Perf] 줄도 한 주기 몫만 담는다. 콜백은 기준점 회차인지 모른다 -- 평소처럼 읽고 비우면 된다.
    //
    // 한 회차의 Info 줄은 Logger::Batch 로 모아 잠금 한 번에 **파일에만** 쓴다(2차 리뷰 C1-02 -- 줄마다 잠금 + 콘솔이면 같은 잠금으로
    // 로그를 남기는 레인이 회차마다 기다린다). 회차 끝에 로그를 비운다(LOG.Flush) -- 강제 종료돼도 끝난 회차의 줄은 파일에 온전히 남는다
    // (리뷰 C1-08). 회차 안에서 예외가 나면 그 회차 줄은 버리고 Error 한 줄을 남긴 뒤 다음 회차로 간다(2차 리뷰 C1-06 -- 관측 기능이
    // 서버를 std::terminate 로 죽이지 않게, ThreadpoolTimer 와 같은 규칙). 예외 다음 회차는 기준점 회차처럼 돌고 줄을 버린다(3차 리뷰 C1-03 --
    // 예외 회차가 못 읽은 계수기가 두 회차 몫으로 한 회차 분모에 들어가지 않게). 그다음 회차부터 다시 한 주기 몫이다.
    class PerfReporter final
    {
    public:
        using Callback = std::function<void(std::chrono::nanoseconds elapsed)>;

        PerfReporter();
        ~PerfReporter();

        PerfReporter(const PerfReporter&) = delete;
        PerfReporter& operator=(const PerfReporter&) = delete;

        // 기준점 회차(줄 버림)를 한 번 돈 뒤 interval 마다(앞 회차가 늦었으면 따라잡지 않고 다음 박자부터) 프로세스·스레드·할당 줄 다음에
        // callback(앞 회차 뒤로 실제 흐른 시간)을 부른다. Stop 뒤 다시 불러도 된다(새 스레드가 기준점부터 다시 돈다, 2차 리뷰 C1-05).
        void Start(const std::chrono::milliseconds interval, Callback callback);

        // 도는 회차가 끝날 때까지 기다리고 스레드를 끝낸다. 여러 번 불러도 된다(소멸자도 부른다).
        void Stop();

    private:
        void Run(std::chrono::milliseconds interval, const Callback& callback);

        // 한 회차. report = false 면 기준점 회차(줄을 버린다). 예외는 여기서 끝난다. 예외 없이 끝났으면 true(false 면 다음 회차를 기준점으로).
        bool RunRound(const Callback& callback, bool report) noexcept;

        // 프로세스·스레드·할당 줄을 한 번 남기고 앞 표본 뒤로 흐른 시간(이번 회차의 분모)을 돌려준다. 지표 스레드 하나만 부른다.
        [[nodiscard]] std::chrono::nanoseconds Log();

        ProcessSampler _sampler;
        ProcessSample _last;
        TrafficStats::Totals _lastTraffic{};

        std::mutex _mutex;
        std::condition_variable _wake;
        bool _stopping{false};
        std::thread _thread;
    };
}
