#pragma once

#include "Server/Core/Src/Metrics/AllocCounters.h"
#include "Server/Core/Src/Metrics/ProcessSampler.h"
#include "Server/Core/Src/Network/TrafficStats.h"

namespace Core
{
    // 프로세스 단위 부하 지표(intervals.perf_ms, 기본 꺼짐)를 한 번에 남긴다. 서버 앱의 지표 타이머가 주기마다 Log 를 부른다.
    //
    //   [Perf] 프로세스  CpuPct(100 = 한 코어) PrivateMB Threads CtxSw(문맥 전환) RecvFrames CtxPerPacket(문맥 전환 / 받은 패킷)
    //   [Perf] 스레드    이름 붙은 스레드마다(레인·io) Name CpuPct CtxSw, 이름 없는 스레드(ODBC·OS 스레드풀 등)는 Name=기타 한 줄로 합친다
    //   [Perf] 할당      자리마다 초당 통과 수(AllocCounters, 켰을 때만 0 이 아니다)
    //
    // 레인(ProducerHolder::LogPerf)·네트워크(Service::LogPerf)·서버 고유 줄은 앱이 따로 부른다.
    // 지표 타이머 스레드 하나에서만 부른다(앞 표본을 들고 있다).
    class PerfReporter final
    {
    public:
        PerfReporter();

        void Log();

    private:
        ProcessSampler _sampler;
        ProcessSample _last;
        TrafficStats::Totals _lastTraffic{};
    };
}
