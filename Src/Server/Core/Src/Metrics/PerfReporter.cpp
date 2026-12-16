#include "pch.h"
#include "Server/Core/Src/Metrics/PerfReporter.h"

#include "Server/Core/Src/Pipeline/MessageProducer.h"
#include "Server/Core/Src/Thread/ThreadName.h"

namespace Core
{
    namespace
    {
        constexpr double kBytesPerMiB = 1024.0 * 1024.0;
    }

    void EnablePerfMetrics(const bool isEnabled, const bool shouldCountAllocs) noexcept
    {
        AllocCounters::Instance().SetEnabled(isEnabled && shouldCountAllocs);
        TrafficStats::Instance().SetEnabled(isEnabled);
        LaneSet::SetActivityEnabled(isEnabled);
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
        {
            // 앞 Stop 의 표시가 남아 있으면 새 스레드가 바로 끝난다.
            const std::lock_guard lock(_mutex);
            _isStopping = false;
        }
        _thread = std::thread([this, interval, callback = std::move(callback)]
        {
            SetCurrentThreadName("Perf");
            Run(interval, callback);
        });
    }

    void PerfReporter::Stop()
    {
        {
            const std::lock_guard lock(_mutex);
            _isStopping = true;
        }
        _wake.notify_all();
        if (_thread.joinable())
        {
            _thread.join();
        }
    }

    void PerfReporter::Run(const std::chrono::milliseconds interval, const Callback& callback)
    {
        bool isLastRoundWhole = TryRunRound(callback, false);

        // 5배 넘게 늦으면 따라잡지 않고 지금부터 다시 센다(RepeatingTimer 와 같은 규칙).
        constexpr int32_t kBypassFactor = 5;
        auto next = std::chrono::steady_clock::now() + interval;
        for (;;)
        {
            {
                std::unique_lock lock(_mutex);
                if (_wake.wait_until(lock, next, [this] { return _isStopping; }))
                {
                    return;
                }
            }

            const auto now = std::chrono::steady_clock::now();
            next = now > next + interval * kBypassFactor ? now + interval : next + interval;
            // 앞 회차가 예외였으면 기준점으로 돈다: 못 읽은 계수기는 두 회차 몫인데 분모는 한 회차라 값이 약 2배가 된다.
            isLastRoundWhole = TryRunRound(callback, isLastRoundWhole);
        }
    }

    bool PerfReporter::TryRunRound(const Callback& callback, const bool shouldReport) noexcept
    {
        bool isWhole = true;
        {
            Logger::Batch batch;
            try
            {
                const auto elapsed = Log();
                if (callback)
                {
                    callback(elapsed);
                }
                if (!shouldReport)
                {
                    batch.Discard();
                }
            }
            catch (...)
            {
                // 반쪽 회차를 남기지 않는다
                batch.Discard();
                isWhole = false;
                LogCaughtException(ELogCategory::General, "지표 회차 예외, 이 회차를 건너뛴다", "지표 회차 알 수 없는 예외, 이 회차를 건너뛴다",
                                   [](auto& /*line*/) {}, "Message");
            }
        }
        // Info 줄은 버퍼에 남으므로 회차마다 비운다: 강제 종료돼도 끝난 회차 줄이 파일에 남게.
        try
        {
            Logger::Instance().Flush();
        }
        catch (...)
        {
        }
        return isWhole;
    }

    std::chrono::nanoseconds PerfReporter::Log()
    {
        auto now = _sampler.Sample();
        const auto delta = ProcessSampler::Diff(_last, now);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now.at - _last.at);
        _last = std::move(now);

        const auto traffic = TrafficStats::Instance().Read();
        const auto recvFrames = traffic.recvFrames - _lastTraffic.recvFrames;
        _lastTraffic = traffic;

        const auto fixed1 = [](const double value) { return std::format("{:.1f}", value); };
        LOG.Info(ELogCategory::Perf, "프로세스")
            .KV("CpuPct", fixed1(delta.cpuPct))
            .KV("PrivateMB", fixed1(static_cast<double>(delta.privateBytes) / kBytesPerMiB))
            .KV("Threads", delta.threads.size())
            .KV("CtxSw", delta.contextSwitches)
            .KV("RecvFrames", recvFrames)
            .KV("CtxPerPacket",
                std::format("{:.2f}",
                            recvFrames > 0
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

        // 초당 값으로 바꿔 남긴다(주기가 1초가 아니어도 같은 단위). 분모는 콜백에 넘기는 경과 시간과 같다.
        const auto values = AllocCounters::Instance().Take();
        const double seconds = std::max(static_cast<double>(elapsed.count()) / 1e9, 1e-3);
        auto entry = LOG.Info(ELogCategory::Perf, "할당");
        entry.KV("Enabled", AllocCounters::Instance().IsEnabled());
        for (size_t index = 0; index < kAllocSiteCount; ++index)
        {
            entry.KV(ToString(static_cast<EAllocSite>(index)),
                     static_cast<uint64_t>(std::llround(static_cast<double>(values[index]) / seconds)));
        }
        return elapsed;
    }
}
