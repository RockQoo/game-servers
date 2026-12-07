#include "pch.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"

namespace Core
{
    PerfReporter::PerfReporter()
        : _last(_sampler.Sample())
        , _lastTraffic(TrafficStats::Instance().Read())
    {
    }

    void PerfReporter::Log()
    {
        auto now = _sampler.Sample();
        const auto delta = ProcessSampler::Diff(_last, now);
        _last = std::move(now);

        const auto traffic = TrafficStats::Instance().Read();
        const auto recvFrames = traffic.recvFrames - _lastTraffic.recvFrames;
        _lastTraffic = traffic;

        const auto fixed1 = [](const double value) { return std::format("{:.1f}", value); };
        LOG.Info(ELogCategory::Perf, "프로세스")
            .KV("CpuPct", fixed1(delta.cpuPct))
            .KV("PrivateMB", fixed1(static_cast<double>(delta.privateBytes) / (1024.0 * 1024.0)))
            .KV("Threads", delta.threads.size())
            .KV("CtxSw", delta.contextSwitches)
            .KV("RecvFrames", recvFrames)
            .KV("CtxPerPacket", std::format("{:.2f}", recvFrames > 0
                                                          ? static_cast<double>(delta.contextSwitches) / static_cast<double>(recvFrames)
                                                          : 0.0));

        double otherCpu = 0;
        uint64_t otherSwitches = 0;
        size_t otherThreads = 0;
        for (const auto& thread : delta.threads)
        {
            if (thread.name.empty())
            {
                otherCpu += thread.cpuPct;
                otherSwitches += thread.contextSwitches;
                ++otherThreads;
                continue;
            }
            LOG.Info(ELogCategory::Perf, "스레드")
                .KV("Name", thread.name).KV("Tid", thread.threadId)
                .KV("CpuPct", fixed1(thread.cpuPct)).KV("CtxSw", thread.contextSwitches);
        }
        LOG.Info(ELogCategory::Perf, "스레드")
            .KV("Name", "기타").KV("Tid", otherThreads)
            .KV("CpuPct", fixed1(otherCpu)).KV("CtxSw", otherSwitches);

        // 초당 값으로 바꿔 남긴다(주기가 1초가 아니어도 같은 단위).
        const auto values = AllocCounters::Instance().Take();
        const double seconds = std::max(delta.seconds, 1e-3);
        auto entry = LOG.Info(ELogCategory::Perf, "할당");
        entry.KV("Enabled", AllocCounters::Instance().IsEnabled());
        for (size_t index = 0; index < kAllocSiteCount; ++index)
        {
            entry.KV(ToString(static_cast<EAllocSite>(index)),
                     static_cast<uint64_t>(std::llround(static_cast<double>(values[index]) / seconds)));
        }
    }
}
