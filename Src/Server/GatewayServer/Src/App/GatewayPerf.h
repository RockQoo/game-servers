#pragma once

#include "Server/Core/Src/Metrics/StripedCounters.h"

// Gateway 의 부하 지표(gateway.cfg intervals.perf_ms, README "부하 측정"). 기본 꺼짐 -- 꺼져 있으면 AddRelay 는 표시 하나만 읽는다.
//
//   릴레이  World 가 보낸 봉투(W2GRelay)에서 알맹이를 꺼내 클라이언트에 보낸 수·바이트(W2GHandler::HandleToClient)
//
// 쓰는 곳은 World 링크 세션의 io 스레드, 읽는 곳은 지표 스레드다. World 와 같은 칸 나눈 계수기(Core::StripedCounters)를 쓴다 --
// 링크가 늘어 io 스레드 여럿이 더해도 한 줄을 다투지 않는다. 전역인 이유는 Core::SendStats 와 같다(관측용 값 때문에
// 처리기 생성자에 참조를 끌고 다니지 않는다).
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

    // 기동 때 한 번(io 스레드 전).
    void SetEnabled(const bool enabled) noexcept { _counters.SetEnabled(enabled); }

    void AddRelay(const size_t bytes) noexcept
    {
        if (!_counters.IsEnabled())
        {
            return;
        }
        _counters.Add(kRelays);
        _counters.Add(kRelayBytes, bytes);
    }

    // clients = 지금 붙어 있는 클라이언트 연결 수.
    void LogAndReset(const size_t clients)
    {
        const auto values = _counters.Take();
        LOG.Info(ELogCategory::Perf, "게이트웨이")
            .KV("Clients", clients)
            .KV("Relays", values[kRelays])
            .KV("RelayBytes", values[kRelayBytes]);
    }

private:
    GatewayPerf() = default;

    enum : size_t
    {
        kRelays,
        kRelayBytes,
        kCount,
    };

    Core::StripedCounters<kCount> _counters;
};
