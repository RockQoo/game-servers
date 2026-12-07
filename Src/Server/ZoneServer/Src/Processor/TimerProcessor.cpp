#include "pch.h"
#include "Processor/TimerProcessor.h"

#include "Processor/ProcessorIds.h"

#include "Server/Core/Src/Pipeline/ProducerHolder.h"

namespace
{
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

    _lastTickAt = std::chrono::steady_clock::now();

    // 만기 자체는 통계를 남기지 않으므로, 만기 핸들러는 다시 PushMsg 로 이 레인에 넣는다
    // (그래야 다른 메시지와 같은 취급을 받는다).
    // 틱 만기에는 원래 박자 시각을 싣는다(부하 지표 LagMs 의 시작점). 콜백은 _tickTimer 가 살아 있는 동안만 돈다(Stop 이 기다린다).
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
    // 만드는 역순으로 멈춘다. Stop() 뒤에는 새 만기가 예약되지 않으므로, 이 다음에 레인을
    // 세우면 이미 들어온 만기까지만 소진되고 끝난다.
    //
    // **객체는 여기서 버리지 않는다.** TIMER 레인이 아직 남은 만기를 처리하며 이 포인터를 읽을 수 있다.
    // 레인이 멈춘 뒤 이 처리기와 함께(소멸자에서) 사라진다.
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
    const auto elapsed = std::chrono::duration_cast<std::chrono::duration<float>>(now - _lastTickAt);
    _lastTickAt = now;

    const ZoneTickBody body{elapsed.count(), NowUt(), timerBody.dueAt};

    // **담당 존마다 하나씩, 그 존의 틱 주인으로 넣는다.** 존이 여럿이어도 여기서 갈라지고,
    // 받는 쪽은 레인이 서로 달라 서로를 기다리지 않는다.
    for (const auto zoneId : _zoneIds)
    {
        const auto target = Ids().ZoneTarget(zoneId);
        Core::PushMsg<Core::EProducerType::Tick>(
            EZoneMsg::ZoneTick, target.tick, target.tickOwner, body);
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
