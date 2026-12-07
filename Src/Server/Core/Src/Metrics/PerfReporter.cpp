#include "pch.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"

#include "Server/Core/Src/Pipeline/MessageProducer.h"

namespace Core
{
    void EnablePerfMetrics(const bool enabled, const bool countAllocs) noexcept
    {
        AllocCounters::Instance().SetEnabled(enabled && countAllocs);
        TrafficStats::Instance().SetEnabled(enabled);
        LaneSet::SetActivityEnabled(enabled);
    }

    PerfReporter::PerfReporter()
        : _last(_sampler.Sample())
        , _lastTraffic(TrafficStats::Instance().Read())
    {
    }

    PerfReporter::~PerfReporter()
    {
        Stop();
    }

    void PerfReporter::Start(const std::chrono::milliseconds interval, Callback callback)
    {
        if (_thread.joinable() || interval <= std::chrono::milliseconds::zero())
        {
            return;
        }
        _thread = std::thread([this, interval, callback = std::move(callback)]() mutable
        {
            ::SetThreadDescription(::GetCurrentThread(), L"Perf");
            Run(interval, std::move(callback));
        });
    }

    void PerfReporter::Stop()
    {
        {
            const std::lock_guard lock(_mutex);
            _stopping = true;
        }
        _wake.notify_all();
        if (_thread.joinable())
        {
            _thread.join();
        }
    }

    void PerfReporter::Run(const std::chrono::milliseconds interval, Callback callback)
    {
        // 드리프트 없는 박자(다음 절대 시각). 5배 넘게 늦으면 따라잡지 않고 지금부터 다시 센다(RepeatingTimer 와 같은 규칙).
        constexpr int32_t kBypassFactor = 5;
        auto lastAt = std::chrono::steady_clock::now();
        auto next = lastAt + interval;
        for (;;)
        {
            {
                std::unique_lock lock(_mutex);
                if (_wake.wait_until(lock, next, [this] { return _stopping; }))
                {
                    return;
                }
            }

            const auto now = std::chrono::steady_clock::now();
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - lastAt);
            lastAt = now;
            next = now > next + interval * kBypassFactor ? now + interval : next + interval;

            Log();
            if (callback)
            {
                callback(elapsed);
            }
            Logger::Instance().Flush();
        }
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
