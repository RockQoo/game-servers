#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"
#include "Server/Core/Src/Metrics/StripedCounters.h"

// World 의 부하 지표(world.cfg intervals.perf_ms, README "부하 측정"). 기본 꺼짐 -- 꺼져 있으면 Add* 는 표시 하나만 읽는다.
// 켜면 WorldApp 의 지표 스레드가 주기마다 한 줄씩 남긴다.
//
//   릴레이  Zone 이 보낸 클라이언트용 봉투(Z2WRelay)를 Gateway 로 넘긴 수·바이트(BasicProcessor::HandleForwardToWorld)
//   DB      SP 묶음 하나(DbProcessor::OnExecute)의 실행 시간, 트랜잭션·SP 수, 실패 수
//
// **전역인 이유**: 쓰는 곳(BASIC·DB 레인의 처리기)과 읽는 곳(지표 스레드)을 잇는 값일 뿐 아무것도 소유하지 않는다 -- 처리기 생성자에
// 관측용 참조를 끌고 다니지 않으려는 것이다(Core::SendStats 와 같은 이유). 릴레이는 모든 BASIC 레인이 더하므로 스레드마다 다른 칸에 더한다
// (Core::StripedCounters -- 계수기 하나를 모든 레인이 다투면 재려는 처리량을 계측이 늘린다, 12-07 리뷰 C1-04).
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

    // 기동 때 한 번(레인 전).
    void SetEnabled(const bool enabled) noexcept { _counters.SetEnabled(enabled); }
    [[nodiscard]] bool IsEnabled() const noexcept { return _counters.IsEnabled(); }

    void AddRelay(const size_t bytes) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _counters.Add(kRelays);
        _counters.Add(kRelayBytes, bytes);
    }

    // SP 묶음 하나를 실행했다(다시 시도 포함 전체 시간). commands = SP 수, transaction = 트랜잭션 하나로 묶었나.
    void AddDbExecute(const std::chrono::nanoseconds elapsed, const size_t commands, const bool transaction, const bool succeeded) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _dbExecute.Record(elapsed);
        _counters.Add(kDbCommands, commands);
        if (transaction)
        {
            _counters.Add(kDbTransactions);
        }
        if (!succeeded)
        {
            _counters.Add(kDbFailures);
        }
    }

    // 지표 스레드 하나가 부른다.
    void LogAndReset()
    {
        const auto db = _dbExecute.SnapshotAndReset();
        const auto values = _counters.Take();
        const auto ms = [](const int64_t ns) { return std::format("{:.2f}", static_cast<double>(ns) / 1'000'000.0); };
        LOG.Info(ELogCategory::Perf, "월드")
            .KV("Relays", values[kRelays])
            .KV("RelayBytes", values[kRelayBytes])
            .KV("DbExec", db.count)
            .KV("DbAvgMs", ms(db.count > 0 ? db.sum / db.count : 0)).KV("DbP99Ms", ms(db.p99)).KV("DbMaxMs", ms(db.max))
            .KV("DbTx", values[kDbTransactions])
            .KV("DbSp", values[kDbCommands])
            .KV("DbFail", values[kDbFailures]);
    }

private:
    WorldPerf() = default;

    enum : size_t
    {
        kRelays,
        kRelayBytes,
        kDbTransactions,
        kDbCommands,
        kDbFailures,
        kCount,
    };

    Core::StripedCounters<kCount> _counters;
    Core::LatencyHistogram _dbExecute;
};
