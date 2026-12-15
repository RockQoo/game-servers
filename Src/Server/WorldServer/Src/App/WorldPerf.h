#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"
#include "Server/Core/Src/Metrics/StripedCounters.h"

// 전역인 이유: 관측용 값 때문에 처리기 생성자에 참조를 끌고 다니지 않으려고(Core::SendStats 와 같다).
// StripedCounters 인 이유: 모든 BASIC 레인이 한 계수기를 다투면 재려는 처리량을 계측이 바꾼다.
class WorldPerf final
{
public:
    [[nodiscard]] static WorldPerf& Instance()
    {
        static WorldPerf s_instance;
        return s_instance;
    }

    WorldPerf(const WorldPerf&) = delete;
    WorldPerf& operator=(const WorldPerf&) = delete;

    // 전제: 기동 때 한 번, 레인 전.
    void SetEnabled(const bool isEnabled) noexcept { _counters.SetEnabled(isEnabled); }
    [[nodiscard]] bool IsEnabled() const noexcept { return _counters.IsEnabled(); }

    // packets = 넘긴 클라이언트행 패킷 수(묶음이면 기록 수), 프레임은 한 번 부를 때 하나.
    void AddRelay(const size_t packets, const size_t bytes) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _counters.Add(kRelays, packets);
        _counters.Add(kRelayFrames);
        _counters.Add(kRelayBytes, bytes);
    }

    // 모르는 Gateway 링크라 버린 묶음. records = 그 안의 기록 수.
    void AddDroppedBundle(const size_t records) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _counters.Add(kDroppedBundles);
        _counters.Add(kDroppedRecords, records);
    }

    // elapsed 는 다시 시도 포함 전체 시간.
    void AddDbExecute(const std::chrono::nanoseconds elapsed, const size_t commands, const bool isTransaction,
                      const bool isSuccess) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _dbExecute.Record(elapsed);
        _counters.Add(kDbCommands, commands);
        if (isTransaction)
        {
            _counters.Add(kDbTransactions);
        }
        if (!isSuccess)
        {
            _counters.Add(kDbFailures);
        }
    }

    // 전제: 지표 스레드 하나만 부른다.
    void LogAndReset()
    {
        const auto db = _dbExecute.SnapshotAndReset();
        const auto values = _counters.Take();
        const auto ms = [](const int64_t ns) { return std::format("{:.2f}", static_cast<double>(ns) / kNsPerMs); };
        LOG.Info(ELogCategory::Perf, "월드")
            .KV("Relays", values[kRelays])
            .KV("RelayFrames", values[kRelayFrames])
            .KV("RelayBytes", values[kRelayBytes])
            .KV("DroppedBundles", values[kDroppedBundles])
            .KV("DroppedRecords", values[kDroppedRecords])
            .KV("DbExec", db.count)
            .KV("DbAvgMs", ms(db.count > 0 ? db.sum / db.count : 0)).KV("DbP99Ms", ms(db.p99)).KV("DbMaxMs", ms(db.max))
            .KV("DbTx", values[kDbTransactions])
            .KV("DbSp", values[kDbCommands])
            .KV("DbFail", values[kDbFailures]);
    }

private:
    WorldPerf() = default;

    static constexpr size_t kRelays = 0;
    static constexpr size_t kRelayFrames = 1;
    static constexpr size_t kRelayBytes = 2;
    static constexpr size_t kDroppedBundles = 3;
    static constexpr size_t kDroppedRecords = 4;
    static constexpr size_t kDbTransactions = 5;
    static constexpr size_t kDbCommands = 6;
    static constexpr size_t kDbFailures = 7;
    static constexpr size_t kCount = 8;

    static constexpr double kNsPerMs = 1'000'000.0;

    Core::StripedCounters<kCount> _counters;
    Core::LatencyHistogram _dbExecute;
};
