#include "pch.h"
#include "Server/Core/Src/Metrics/ServerMetrics.h"

namespace Core
{
    void ServerMetrics::Enable(const std::chrono::milliseconds perfInterval, const bool shouldCountAllocs)
    {
        _perfInterval = perfInterval;
        EnablePerfMetrics(IsPerfEnabled(), shouldCountAllocs);
    }

    bool ServerMetrics::IsPerfEnabled() const noexcept
    {
        return _perfInterval > std::chrono::milliseconds::zero();
    }

    void ServerMetrics::Start(PerfReporter::Callback onPerf, const std::chrono::milliseconds statsInterval,
                              RepeatingTimer::Callback onStats)
    {
        if (_perfInterval > std::chrono::milliseconds::zero())
        {
            _perfReporter = std::make_unique<PerfReporter>();
            _perfReporter->Start(_perfInterval, std::move(onPerf));
        }
        else if (onStats && statsInterval > std::chrono::milliseconds::zero())
        {
            _statsTimer = std::make_unique<RepeatingTimer>();
            _statsTimer->Start(statsInterval, std::move(onStats));
        }
    }

    void ServerMetrics::Stop()
    {
        if (_perfReporter)
        {
            _perfReporter->Stop();
        }
        if (_statsTimer)
        {
            _statsTimer->Stop();
        }
    }
}
