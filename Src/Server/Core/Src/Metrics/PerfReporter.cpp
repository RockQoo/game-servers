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
        {
            // Stop 뒤 다시 Start 할 때 앞 Stop 의 표시가 남아 있으면 새 스레드가 바로 끝난다(2차 리뷰 C1-05).
            const std::lock_guard lock(_mutex);
            _stopping = false;
        }
        _thread = std::thread([this, interval, callback = std::move(callback)]
        {
            ::SetThreadDescription(::GetCurrentThread(), L"Perf");
            Run(interval, callback);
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

    void PerfReporter::Run(const std::chrono::milliseconds interval, const Callback& callback)
    {
        // 기준점: 기동 몫을 털어 내고 표본 시각을 맞춘다(줄은 버린다).
        bool lastRoundWhole = RunRound(callback, false);

        // 드리프트 없는 박자(다음 절대 시각). 5배 넘게 늦으면 따라잡지 않고 지금부터 다시 센다(RepeatingTimer 와 같은 규칙).
        constexpr int32_t kBypassFactor = 5;
        auto next = std::chrono::steady_clock::now() + interval;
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
            next = now > next + interval * kBypassFactor ? now + interval : next + interval;
            // 앞 회차가 예외로 끝났으면 이번 회차는 기준점처럼 돌고 줄을 버린다(12-07 3차 리뷰 C1-03). 예외 회차가 못 읽은 계수기
            // (예외 뒤 콜백 몫)는 두 회차 몫이 쌓였는데 분모(경과 시간)는 한 회차라 비율·초당 값이 약 2배가 된다 -- 여기서 털어 낸다.
            lastRoundWhole = RunRound(callback, lastRoundWhole);
        }
    }

    bool PerfReporter::RunRound(const Callback& callback, const bool report) noexcept
    {
        bool whole = true;
        {
            Logger::Batch batch;
            try
            {
                const auto elapsed = Log();
                if (callback)
                {
                    callback(elapsed);
                }
                if (!report)
                {
                    batch.Discard();
                }
            }
            catch (const std::exception& ex)
            {
                batch.Discard();   // 반쪽 회차를 남기지 않는다
                whole = false;
                LOG.Error(ELogCategory::General, "지표 회차 예외, 이 회차를 건너뛴다").KV("Message", ex.what());
            }
            catch (...)
            {
                batch.Discard();
                whole = false;
                LOG.Error(ELogCategory::General, "지표 회차 알 수 없는 예외, 이 회차를 건너뛴다");
            }
        }
        try
        {
            Logger::Instance().Flush();
        }
        catch (...)
        {
        }
        return whole;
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
