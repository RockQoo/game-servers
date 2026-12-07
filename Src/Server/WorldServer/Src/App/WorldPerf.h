#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"

// World 의 부하 지표(world.cfg intervals.perf_ms, README "부하 측정"). 기본 꺼짐 -- 꺼져 있으면 Add* 는 표시 하나만 읽는다.
// 켜면 WorldApp 의 지표 타이머가 주기마다 한 줄씩 남긴다.
//
//   릴레이  Zone 이 보낸 클라이언트용 봉투(Z2WRelay)를 Gateway 로 넘긴 수·바이트(BasicProcessor::HandleForwardToWorld)
//   DB      SP 묶음 하나(DbProcessor::OnExecute)의 실행 시간, 트랜잭션·SP 수, 실패 수
//
// **전역인 이유**: 쓰는 곳(BASIC·DB 레인의 처리기)과 읽는 곳(지표 타이머)을 잇는 값일 뿐 아무것도 소유하지 않는다 -- 처리기 생성자에
// 관측용 참조를 끌고 다니지 않으려는 것이다(Core::SendStats 와 같은 이유). 여러 레인이 동시에 더하므로 원자 RMW, 계수기마다 캐시 라인을 띄운다.
// C4324(맞춤 때문에 채움)는 의도한 결과다 -- 계수기마다 캐시 라인을 띄우므로 클래스 전체가 64바이트 단위로 채워진다(Core::MessageProducer::LaneCounter 주석).
#pragma warning(push)
#pragma warning(disable : 4324)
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
    void SetEnabled(const bool enabled) noexcept { _enabled.store(enabled, std::memory_order_relaxed); }
    [[nodiscard]] bool IsEnabled() const noexcept { return _enabled.load(std::memory_order_relaxed); }

    void AddRelay(const size_t bytes) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _relays.value.fetch_add(1, std::memory_order_relaxed);
        _relayBytes.value.fetch_add(bytes, std::memory_order_relaxed);
    }

    // SP 묶음 하나를 실행했다(다시 시도 포함 전체 시간). commands = SP 수, transaction = 트랜잭션 하나로 묶었나.
    void AddDbExecute(const std::chrono::nanoseconds elapsed, const size_t commands, const bool transaction, const bool succeeded) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _dbExecute.Record(elapsed);
        _dbCommands.value.fetch_add(commands, std::memory_order_relaxed);
        if (transaction)
        {
            _dbTransactions.value.fetch_add(1, std::memory_order_relaxed);
        }
        if (!succeeded)
        {
            _dbFailures.value.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // 지표 타이머 하나가 부른다.
    void LogAndReset()
    {
        const auto db = _dbExecute.SnapshotAndReset();
        const auto ms = [](const int64_t ns) { return std::format("{:.2f}", static_cast<double>(ns) / 1'000'000.0); };
        LOG.Info(ELogCategory::Perf, "월드")
            .KV("Relays", _relays.value.exchange(0, std::memory_order_relaxed))
            .KV("RelayBytes", _relayBytes.value.exchange(0, std::memory_order_relaxed))
            .KV("DbExec", db.count)
            .KV("DbAvgMs", ms(db.count > 0 ? db.sum / db.count : 0)).KV("DbP99Ms", ms(db.p99)).KV("DbMaxMs", ms(db.max))
            .KV("DbTx", _dbTransactions.value.exchange(0, std::memory_order_relaxed))
            .KV("DbSp", _dbCommands.value.exchange(0, std::memory_order_relaxed))
            .KV("DbFail", _dbFailures.value.exchange(0, std::memory_order_relaxed));
    }

private:
    WorldPerf() = default;

    struct alignas(64) Counter
    {
        std::atomic<uint64_t> value{0};
    };

    std::atomic<bool> _enabled{false};
    Counter _relays;
    Counter _relayBytes;
    Counter _dbTransactions;
    Counter _dbCommands;
    Counter _dbFailures;
    Core::LatencyHistogram _dbExecute;
};
#pragma warning(pop)
