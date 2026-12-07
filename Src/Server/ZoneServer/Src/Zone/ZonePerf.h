#pragma once

#include "Server/Core/Src/Metrics/LatencyHistogram.h"
#include "Server/Common/Src/Ids.h"

// 존 하나의 부하 지표(zone.cfg intervals.perf_ms, README "부하 측정"). 기본은 꺼져 있고 켜면 ZoneApp 의 지표 스레드(Core::PerfReporter)가 주기마다
// LogAndReset 으로 한 줄([Perf] 존)을 남긴다. 꺼져 있으면 부르는 쪽이 IsEnabled 로 거르거나 Add* 가 표시 하나만 읽는다.
//
// **누가 쓰나**: 틱 시간·지연·단계 시간·유닛 수·처치 수·이동 받는 사람 수는 그 존의 TICK 레인 하나, 팬아웃 수는 그 존의
// BROADCAST 레인 하나가 쓴다. 읽어 비우는 것은 지표 스레드 하나다. 그래서 잠금 없이 원자 값(relaxed)만 쓴다 -- 재는 일이
// 재려는 레인을 붙잡지 않게. 계수기마다 캐시 라인을 띄운다(TICK 과 BROADCAST 가 서로의 줄을 뺏지 않게).
class ZonePerf final
{
public:
    // Zone::Tick 의 단계. 단계별 시간 합으로 "틱이 느려졌다"가 어느 단계 때문인지 가른다(프로파일러 없이 보는 첫 단서).
    enum class EPhase : uint8_t
    {
        Units,     // 유닛 병렬 틱(UnitContainer::Tick -- 이동 적분, 몬스터 두뇌, 플레이어 콘텐츠 틱)
        Resolve,   // 경계 너머 타격 꺼내기 + 전투 2단계(CombatResolver::Resolve -- 적중 적용, 통지, 처치·룻)
        Spawn,     // 동료 부르기 + 몬스터 다시 세우기 + 바닥 룻 치우기
        EndTick,   // 컨테이너 편입·파괴 확정(UnitContainer::OnEndTick)
        Aoi,       // 시야 갱신(Zone::UpdateAoi -- 격자, 출현·사라짐·이동 통지 모으기)
        Ghost,     // 고스트 조각 만들기·올리기(SendGhostSync)
        After,     // 틱 뒤 TickProcessor 일(바로 비우기 요청, 존 이동 요청, 처치 지급 넘기기)
        Count,
    };

    Core::LatencyHistogram tick;   // 틱 한 번(TickProcessor::OnZoneTick 전체)
    Core::LatencyHistogram lag;    // 틱 타이머의 원래 박자 시각부터 틱이 시작할 때까지 -- 박자보다 얼마나 늦게 돌았나(스레드풀 콜백 지연 +
                                   // TIMER 레인 + TICK 레인 대기). 5배 넘게 늦어 건너뛴 박자는 돌지 않으므로 여기 없고 TickBypass 로 따로 센다

    void AddPhase(const EPhase phase, const std::chrono::nanoseconds elapsed) noexcept
    {
        _phaseNs[static_cast<size_t>(phase)].value.fetch_add(elapsed.count(), std::memory_order_relaxed);
    }

    // TICK 레인이 틱마다(지표가 켜졌을 때만) 옮겨 두는 유닛 수(UnitContainer 가 편입·파괴 때 고친 값, 순회 없음). 컨테이너를 지표 스레드가 직접 보지 않게.
    void StoreCounts(const uint32_t players, const uint32_t monsters, const uint32_t loots, const uint32_t ghosts) noexcept
    {
        _players.value.store(players, std::memory_order_relaxed);
        _monsters.value.store(monsters, std::memory_order_relaxed);
        _loots.value.store(loots, std::memory_order_relaxed);
        _ghosts.value.store(ghosts, std::memory_order_relaxed);
    }

    void AddKill() noexcept
    {
        if (IsEnabled())
        {
            _kills.value.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // 한 틱의 이동 통지(UpdateAoi): 위치가 확정돼 통지된 유닛 수와 그 통지를 받은 사람 수(한 유닛이 사람 N 명에게 가면 N).
    // 플레이어만 따로 센다 -- "사람 한 명이 움직이면 몇 명이 받나"를 몬스터 이동과 섞지 않으려는 것이다.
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

    // 팬아웃 한 번(BroadcastProcessor::OnFanout): 받는 사람 수만큼 봉투 프레임이 만들어지고 World 링크로 나간다.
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

    // 켜졌는지(존이 뜰 때 한 번, 레인 시작 전). 꺼져 있으면 틱이 시간을 재지도 유닛 수를 세지도 않는다.
    void SetEnabled(const bool enabled) noexcept { _enabled = enabled; }
    [[nodiscard]] bool IsEnabled() const noexcept { return _enabled; }

    // 지표 스레드가 부른다. elapsed = 앞 호출 뒤로 실제 흐른 시간(단계 비율의 분모, 12-07 리뷰 C1-06), tickBypasses = 그 사이 틱 타이머가
    // 건너뛴 박자 수(프로세스의 틱 타이머 하나 몫이라 이 프로세스의 존 줄마다 같은 값이다).
    void LogAndReset(const Common::ZoneId zoneId, const std::chrono::nanoseconds elapsed, const int64_t tickBypasses);

private:
#pragma warning(push)
#pragma warning(disable : 4324)   // 맞춤 때문에 채움 -- 의도한 결과(Core::MessageProducer::LaneCounter 주석)
    struct alignas(64) Counter
    {
        std::atomic<int64_t> value{0};
    };
#pragma warning(pop)

    bool _enabled{false};
    std::array<Counter, static_cast<size_t>(EPhase::Count)> _phaseNs{};
    Counter _players;
    Counter _monsters;
    Counter _loots;
    Counter _ghosts;
    Counter _kills;
    Counter _movedUnits;
    Counter _moveRecipients;
    Counter _movedPlayers;
    Counter _playerMoveRecipients;
    Counter _fanouts;
    Counter _fanoutFrames;
    Counter _fanoutBytes;
};
