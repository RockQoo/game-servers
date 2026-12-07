#pragma once

// Gateway 의 부하 지표(gateway.cfg intervals.perf_ms, README "부하 측정"). 기본 꺼짐 -- 꺼져 있으면 AddRelay 는 표시 하나만 읽는다.
//
//   릴레이  World 가 보낸 봉투(W2GRelay)에서 알맹이를 꺼내 클라이언트에 보낸 수·바이트(W2GHandler::HandleToClient)
//
// 쓰는 곳은 World 링크 세션의 io 스레드, 읽는 곳은 지표 타이머다. 전역인 이유는 Core::SendStats 와 같다(관측용 값 때문에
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
    void SetEnabled(const bool enabled) noexcept { _enabled.store(enabled, std::memory_order_relaxed); }

    void AddRelay(const size_t bytes) noexcept
    {
        if (!_enabled.load(std::memory_order_relaxed))
        {
            return;
        }
        _relays.fetch_add(1, std::memory_order_relaxed);
        _relayBytes.fetch_add(bytes, std::memory_order_relaxed);
    }

    // clients = 지금 붙어 있는 클라이언트 연결 수.
    void LogAndReset(const size_t clients)
    {
        LOG.Info(ELogCategory::Perf, "게이트웨이")
            .KV("Clients", clients)
            .KV("Relays", _relays.exchange(0, std::memory_order_relaxed))
            .KV("RelayBytes", _relayBytes.exchange(0, std::memory_order_relaxed));
    }

private:
    GatewayPerf() = default;

    std::atomic<bool> _enabled{false};
    std::atomic<uint64_t> _relays{0};
    std::atomic<uint64_t> _relayBytes{0};
};
