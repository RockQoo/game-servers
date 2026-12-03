#include "pch.h"
#include "Processor/TimerProcessor.h"

#include "Processor/ProcessorIds.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

TimerProcessor::~TimerProcessor()
{
    Stop();
}

void TimerProcessor::RegistHandler()
{
    Regist(EWorldMsg::TimerShortTick, &TimerProcessor::OnShortTick);
    Regist(EWorldMsg::TimerLongTick,  &TimerProcessor::OnLongTick);
}

void TimerProcessor::Start()
{
    auto* const timerProducer = Core::GetProducer<Core::EProducerType::Timer>();
    if (timerProducer == nullptr)
    {
        LOG.Warning(ELogCategory::General, "TIMER 레인이 없어 주기 작업을 걸지 않는다");
        return;
    }

    // 만기 자체는 통계를 남기지 않으므로, 만기 핸들러는 다시 PushMsg로 이 레인에 넣는다
    // (그래야 다른 메시지와 같은 취급을 받는다).
    _shortTimer = std::make_unique<Core::RepeatingTimer>();
    _shortTimer->Start(std::chrono::duration_cast<std::chrono::milliseconds>(kShortInterval),
        []
        {
            Core::PushMsg<Core::EProducerType::Timer>(
                EWorldMsg::TimerShortTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
        });

    _longTimer = std::make_unique<Core::RepeatingTimer>();
    _longTimer->Start(std::chrono::duration_cast<std::chrono::milliseconds>(kLongInterval),
        []
        {
            Core::PushMsg<Core::EProducerType::Timer>(
                EWorldMsg::TimerLongTick, Ids().timer, Core::OwnerId{kGlobalQueryKey});
        });

    LOG.Info(ELogCategory::General, "주기 작업 타이머 시작")
        .KV("ShortMinutes", kShortInterval.count())
        .KV("LongMinutes", std::chrono::duration_cast<std::chrono::minutes>(kLongInterval).count());
}

void TimerProcessor::Stop()
{
    // 만드는 역순으로 멈춘다. Stop() 뒤에는 새 만기가 예약되지 않으므로, 이 다음에 TIMER
    // 레인을 세우면 이미 들어온 만기까지만 소진되고 끝난다.
    //
    // **객체는 여기서 버리지 않는다.** TIMER 레인이 아직 남은 만기를 처리하며 이 포인터를 읽을 수 있다.
    // 레인이 멈춘 뒤 이 처리기와 함께(소멸자에서) 사라진다.
    if (_longTimer)
    {
        _longTimer->Stop();
    }
    if (_shortTimer)
    {
        _shortTimer->Stop();
    }
}

void TimerProcessor::OnShortTick(const Core::OwnerId& /*owner*/)
{
    ++_shortTickCount;

    // 아직 붙은 작업이 없다. 붙일 때는 **여기서 처리하지 말고** 그 작업의 주인으로 원래
    // 레인에 넣는다 -- 예: PushMsg<Basic>(msgId, Ids().main, OwnerId(playerId), body).
    LOG.Info(ELogCategory::General, "5분 주기 만기")
        .KV("Count", _shortTickCount)
        .KV("Bypass", _shortTimer ? _shortTimer->BypassCount() : 0);
}

void TimerProcessor::OnLongTick(const Core::OwnerId& /*owner*/)
{
    ++_longTickCount;

    LOG.Info(ELogCategory::General, "1시간 주기 만기")
        .KV("Count", _longTickCount)
        .KV("Bypass", _longTimer ? _longTimer->BypassCount() : 0);
}
