#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"
#include "Server/Common/Src/Ids.h"

// 존 하나의 부하 지표(zone.cfg intervals.perf_ms, Docs/perf-metrics.html). 켜면 지표 스레드(Core::PerfReporter)가 주기마다 LogAndReset 한다.
// TICK·BROADCAST 레인이 더하고 지표 스레드가 읽어 비운다(팬아웃 수만 BROADCAST, 나머지는 TICK). 그래서 잠금 없이 relaxed 원자값만 쓴다
// (재는 일이 레인을 붙잡지 않게). 계수기마다 캐시 라인을 띄운다(TICK 과 BROADCAST 가 서로의 줄을 뺏지 않게).
class ZonePerf final
{
public:
    // Zone::Tick 의 단계. 틱이 느려진 것이 어느 단계 때문인지 가른다.
    enum class EPhase : uint8_t
    {
        Units,
        // 경계 너머 타격 꺼내기 포함
        Resolve,
        // 동료 부르기(ApplyAssists) 포함
        Spawn,
        EndTick,
        Aoi,
        Ghost,
        // 틱 뒤 TickProcessor 일(바로 비우기 요청, 존 이동 요청, 처치 지급 넘기기)
        After,
        Count,
    };

    // TickProcessor::OnZoneTick 전체
    void RecordTick(const std::chrono::nanoseconds elapsed) noexcept { _tick.Record(elapsed); }
    // 박자 시각부터 틱 시작까지. 5배 넘게 늦어 건너뛴 박자는 여기 없고 TickBypass 로 센다
    void RecordLag(const std::chrono::nanoseconds elapsed) noexcept { _lag.Record(elapsed); }

    void AddPhase(const EPhase phase, const std::chrono::nanoseconds elapsed) noexcept
    {
        _phaseNs[static_cast<size_t>(phase)].value.fetch_add(elapsed.count(), std::memory_order_relaxed);
    }

    // 지표 스레드가 컨테이너를 직접 보지 않게 TICK 레인이 옮겨 둔다.
    void StoreCounts(const uint32_t players, const uint32_t monsters, const uint32_t loots,
                     const uint32_t ghosts) noexcept
    {
        _players.value.store(players, std::memory_order_relaxed);
        _monsters.value.store(monsters, std::memory_order_relaxed);
        _loots.value.store(loots, std::memory_order_relaxed);
        _ghosts.value.store(ghosts, std::memory_order_relaxed);
    }

    // 앞 틱이 아직 큐에 있어 넣지 않은 박자 수(TimerProcessor 의 ZoneTickGate).
    void AddTickMerged(const int64_t beats) noexcept
    {
        if (beats != 0 && IsEnabled())
        {
            _tickMerged.value.fetch_add(beats, std::memory_order_relaxed);
        }
    }

    void AddKill() noexcept
    {
        if (IsEnabled())
        {
            _kills.value.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // 플레이어만 따로 센다: "사람 한 명이 움직이면 몇 명이 받나"를 몬스터 이동과 섞지 않으려는 것이다.
    struct MoveCounts
    {
        uint64_t units{};
        uint64_t recipients{};
        uint64_t players{};
        uint64_t playerRecipients{};
    };
    void AddMoves(const MoveCounts& counts) noexcept
    {
        _movedUnits.value.fetch_add(static_cast<int64_t>(counts.units), std::memory_order_relaxed);
        _moveRecipients.value.fetch_add(static_cast<int64_t>(counts.recipients), std::memory_order_relaxed);
        _movedPlayers.value.fetch_add(static_cast<int64_t>(counts.players), std::memory_order_relaxed);
        _playerMoveRecipients.value.fetch_add(static_cast<int64_t>(counts.playerRecipients), std::memory_order_relaxed);
    }

    void AddFanout(const size_t frames, const size_t bytes) noexcept
    {
        if (!IsEnabled())
        {
            return;
        }
        _fanouts.value.fetch_add(1, std::memory_order_relaxed);
        _fanoutFrames.value.fetch_add(static_cast<int64_t>(frames), std::memory_order_relaxed);
        _fanoutBytes.value.fetch_add(static_cast<int64_t>(bytes), std::memory_order_relaxed);
    }

    // 존이 뜰 때 한 번(레인 시작 전).
    void SetEnabled(const bool isEnabled) noexcept { _isEnabled = isEnabled; }
    [[nodiscard]] bool IsEnabled() const noexcept { return _isEnabled; }

    // 지표 스레드가 부른다. elapsed = 실제 흐른 시간(단계 비율의 분모). tickBypasses 는 프로세스의 틱 타이머 하나 몫이라
    // 이 프로세스의 존 줄마다 같은 값이다.
    void LogAndReset(const Common::ZoneId zoneId, const std::chrono::nanoseconds elapsed, const int64_t tickBypasses);

private:
#pragma warning(push)
#pragma warning(disable : 4324)   // 맞춤 때문에 채움 -- 의도한 결과(Core::MessageProducer::LaneCounter 주석)
    struct alignas(std::hardware_destructive_interference_size) Counter
    {
        std::atomic<int64_t> value{0};
    };
#pragma warning(pop)

    bool _isEnabled{false};
    Core::LatencyHistogram _tick;
    Core::LatencyHistogram _lag;
    std::array<Counter, static_cast<size_t>(EPhase::Count)> _phaseNs{};
    Counter _players;
    Counter _monsters;
    Counter _loots;
    Counter _ghosts;
    Counter _kills;
    Counter _tickMerged;
    Counter _movedUnits;
    Counter _moveRecipients;
    Counter _movedPlayers;
    Counter _playerMoveRecipients;
    Counter _fanouts;
    Counter _fanoutFrames;
    Counter _fanoutBytes;
};
