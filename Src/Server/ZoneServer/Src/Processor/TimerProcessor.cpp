#include "pch.h"
#include "Processor/TimerProcessor.h"

#include "Processor/ProcessorIds.h"

#include "Server/Core/Src/Pipeline/ProducerHolder.h"

namespace
{
    // 크게 밀린 뒤 한 틱이 다 지면 몬스터가 한 걸음에 멀리 뛴다. 넘는 시간은 버린다(그만큼 세계가 느려진다).
    constexpr std::chrono::duration<float> kMaxTickDelta{1.0f};

    [[nodiscard]] int64_t NowUt()
    {
        return std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
}

TimerProcessor::TimerProcessor(std::vector<Common::ZoneId> zoneIds,
                               const std::chrono::milliseconds tickInterval,
                               const std::chrono::milliseconds fanoutFlushInterval)
    : _zoneIds(std::move(zoneIds))
    , _tickInterval(tickInterval)
    , _fanoutFlushInterval(fanoutFlushInterval)
    , _gates(_zoneIds.size())
    , _lastPushedTimes(_zoneIds.size())
{
}

TimerProcessor::~TimerProcessor()
{
    Stop();
}

void TimerProcessor::RegistHandler()
{
    Regist(EZoneMsg::TimerTick, &TimerProcessor::OnTimerTick);
    Regist(EZoneMsg::TimerFanoutFlush, &TimerProcessor::OnTimerFanoutFlush);
}

void TimerProcessor::Start()
{
    if (Core::GetProducer<Core::EProducerType::Timer>() == nullptr)
    {
        LOG.Warning(ELogCategory::General, "TIMER 레인이 없어 주기 작업을 걸지 않는다");
        return;
    }

    std::ranges::fill(_lastPushedTimes, std::chrono::steady_clock::now());

    // 만기는 이 레인에 다시 넣는다: 그래야 레인 통계에 잡히고 다른 메시지와 같은 취급을 받는다.
    // 콜백이 잡은 timer 는 _tickTimer 가 살아 있는 동안만 쓴다(Stop 이 콜백을 기다린다).
    _tickTimer = std::make_unique<Core::RepeatingTimer>();
    _tickTimer->Start(_tickInterval, [timer = _tickTimer.get()]
    {
        Core::PushMsg<Core::EProducerType::Timer>(
            EZoneMsg::TimerTick, Ids().timer, Core::OwnerId{kGlobalQueryKey}, TimerTickBody{timer->DueAt()});
    });

    _fanoutFlushTimer = std::make_unique<Core::RepeatingTimer>();
    _fanoutFlushTimer->Start(_fanoutFlushInterval, []
    {
        Core::PushMsg<Core::EProducerType::Timer>(
            EZoneMsg::TimerFanoutFlush, Ids().timer, Core::OwnerId{kGlobalQueryKey});
    });

    LOG.Info(ELogCategory::General, "주기 작업 타이머 시작")
        .KV("TickMs", _tickInterval.count())
        .KV("FanoutFlushMs", _fanoutFlushInterval.count())
        .KV("Zones", _zoneIds.size());
}

void TimerProcessor::Stop()
{
    // 타이머 객체는 여기서 버리지 않는다: TIMER 레인이 남은 만기를 처리하며 읽을 수 있어 소멸자에서 사라진다.
    if (_fanoutFlushTimer)
    {
        _fanoutFlushTimer->Stop();
    }
    if (_tickTimer)
    {
        _tickTimer->Stop();
    }
}

int64_t TimerProcessor::TickBypassCount() const noexcept
{
    return _tickTimer ? _tickTimer->BypassCount() : 0;
}

void TimerProcessor::OnTimerTick(const Core::OwnerId& /*owner*/, const TimerTickBody& timerBody)
{
    ++_tickCount;

    const auto now = std::chrono::steady_clock::now();
    const auto nowUt = NowUt();

    for (const auto [index, zoneId] : std::views::enumerate(_zoneIds))
    {
        auto& gate = _gates[static_cast<size_t>(index)];
        if (gate.isQueued.exchange(true, std::memory_order_acq_rel))
        {
            gate.mergedBeats.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        auto& lastPushedAt = _lastPushedTimes[static_cast<size_t>(index)];
        const auto elapsed = std::min(std::chrono::duration_cast<std::chrono::duration<float>>(now - lastPushedAt),
                                      kMaxTickDelta);
        lastPushedAt = now;

        const auto target = Ids().ZoneTarget(zoneId);
        try
        {
            Core::PushMsg<Core::EProducerType::Tick>(EZoneMsg::ZoneTick, target.tick, target.tickOwner,
                                                     ZoneTickBody{elapsed.count(), nowUt, timerBody.dueAt, &gate});
        }
        catch (...)
        {
            // 넣지 못했는데 표시가 남으면 그 존 틱이 다시는 안 들어간다.
            gate.isQueued.store(false, std::memory_order_release);
            throw;
        }
    }
}

void TimerProcessor::OnTimerFanoutFlush(const Core::OwnerId& /*owner*/)
{
    for (const auto zoneId : _zoneIds)
    {
        const auto target = Ids().ZoneTarget(zoneId);
        Core::PushMsg<Core::EProducerType::Broadcast>(
            EZoneMsg::FanoutFlush, target.broadcast, target.broadcastOwner);
    }
}
