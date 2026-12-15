#pragma once

#include "Server/Core/Src/Metrics/StripedCounters.h"

// 쓰는 곳은 World 링크 io 스레드, 읽는 곳은 지표 스레드다. StripedCounters 라 io 스레드가 늘어도 한 줄을 다투지 않는다.
// 전역인 이유: 관측용 값 때문에 처리기 생성자에 참조를 끌고 다니지 않으려고(Core::SendStats 와 같다).
class GatewayPerf final
{
public:
    [[nodiscard]] static GatewayPerf& Instance()
    {
        static GatewayPerf s_instance;
        return s_instance;
    }

    GatewayPerf(const GatewayPerf&) = delete;
    GatewayPerf& operator=(const GatewayPerf&) = delete;

    // 전제: 기동 때 한 번, io 스레드 전.
    void SetEnabled(const bool isEnabled) noexcept { _counters.SetEnabled(isEnabled); }

    void AddRelay(const size_t bytes) noexcept
    {
        if (!_counters.IsEnabled())
        {
            return;
        }
        _counters.Add(kRelays);
        _counters.Add(kRelayBytes, bytes);
    }

    void AddWorldFrame() noexcept
    {
        if (!_counters.IsEnabled())
        {
            return;
        }
        _counters.Add(kWorldFrames);
    }

    void LogAndReset(const size_t clients)
    {
        const auto values = _counters.Take();
        LOG.Info(ELogCategory::Perf, "게이트웨이")
            .KV("Clients", clients)
            .KV("Relays", values[kRelays])
            .KV("WorldFrames", values[kWorldFrames])
            .KV("RelayBytes", values[kRelayBytes]);
    }

private:
    GatewayPerf() = default;

    static constexpr size_t kRelays = 0;
    static constexpr size_t kWorldFrames = 1;
    static constexpr size_t kRelayBytes = 2;
    static constexpr size_t kCount = 3;

    Core::StripedCounters<kCount> _counters;
};
