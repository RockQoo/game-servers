#include "pch.h"
#include "Zone/ZonePerf.h"

namespace
{
    constexpr double kNsPerMs = 1'000'000.0;
    constexpr double kPercent = 100.0;
}

void ZonePerf::LogAndReset(const Common::ZoneId zoneId, const std::chrono::nanoseconds elapsed,
                           const int64_t tickBypasses)
{
    const auto tickSnapshot = _tick.SnapshotAndReset();
    const auto lagSnapshot = _lag.SnapshotAndReset();
    const auto intervalNs = static_cast<double>(std::max<int64_t>(elapsed.count(), 1));

    // 시간은 ms(소수 둘째 자리). 틱 50ms 와 바로 견주려는 것이다.
    const auto ms = [](const int64_t ns) { return std::format("{:.2f}", static_cast<double>(ns) / kNsPerMs); };
    const auto avg = [](const Core::HistogramSnapshot& s) { return s.count > 0 ? s.sum / s.count : 0; };
    // 단계마다 이 구간에서 쓴 비율(%, 100 = 그 존의 TICK 스레드가 그 단계만 했다).
    const auto phase = [&](const EPhase which)
    {
        const auto ns = _phaseNs[static_cast<size_t>(which)].value.exchange(0, std::memory_order_relaxed);
        return std::format("{:.1f}", static_cast<double>(ns) * kPercent / intervalNs);
    };
    const auto take = [](Counter& counter) { return counter.value.exchange(0, std::memory_order_relaxed); };
    const auto ratio = [](const int64_t numerator, const int64_t denominator)
    {
        return std::format("{:.2f}",
                           denominator > 0 ? static_cast<double>(numerator) / static_cast<double>(denominator) : 0.0);
    };

    const auto movedUnits = take(_movedUnits);
    const auto moveRecipients = take(_moveRecipients);
    const auto movedPlayers = take(_movedPlayers);
    const auto playerMoveRecipients = take(_playerMoveRecipients);

    LOG.Info(ELogCategory::Perf, "존")
        .KV("Zone", zoneId)
        .KV("Ticks", tickSnapshot.count)
        .KV("TickAvgMs", ms(avg(tickSnapshot)))
        .KV("TickP50Ms", ms(tickSnapshot.p50))
        .KV("TickP99Ms", ms(tickSnapshot.p99))
        .KV("TickMaxMs", ms(tickSnapshot.max))
        .KV("LagAvgMs", ms(avg(lagSnapshot)))
        .KV("LagP99Ms", ms(lagSnapshot.p99))
        .KV("LagMaxMs", ms(lagSnapshot.max))
        .KV("TickBypass", tickBypasses)
        .KV("TickMerged", take(_tickMerged))
        .KV("UnitsPct", phase(EPhase::Units))
        .KV("ResolvePct", phase(EPhase::Resolve))
        .KV("SpawnPct", phase(EPhase::Spawn))
        .KV("EndTickPct", phase(EPhase::EndTick))
        .KV("AoiPct", phase(EPhase::Aoi))
        .KV("GhostPct", phase(EPhase::Ghost))
        .KV("AfterPct", phase(EPhase::After))
        .KV("Players", _players.value.load(std::memory_order_relaxed))
        .KV("Monsters", _monsters.value.load(std::memory_order_relaxed))
        .KV("Loots", _loots.value.load(std::memory_order_relaxed))
        .KV("Ghosts", _ghosts.value.load(std::memory_order_relaxed))
        .KV("Kills", take(_kills))
        .KV("MovedUnits", movedUnits).KV("MoveRecipients", moveRecipients)
        .KV("RecipientsPerMove", ratio(moveRecipients, movedUnits))
        .KV("MovedPlayers", movedPlayers).KV("PlayerMoveRecipients", playerMoveRecipients)
        .KV("RecipientsPerPlayerMove", ratio(playerMoveRecipients, movedPlayers))
        .KV("Fanouts", take(_fanouts))
        .KV("FanoutFrames", take(_fanoutFrames))
        .KV("FanoutBytes", take(_fanoutBytes));
}
