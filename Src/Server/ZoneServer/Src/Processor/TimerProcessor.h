#pragma once

#include "Processor/ZoneMsg.h"

#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"
#include "Server/Common/Src/Ids.h"

// 여기서 일을 하지 않는다: 스레드가 하나라 무거우면 다른 주기 작업이 다 밀린다. 만기 판정만 하고 실제 일은
// 그 주인으로 원래 레인에 넣는다(틱은 TICK, 팬아웃 비우기는 BROADCAST).
// 전제: Stop() 은 레인을 세우기 전에 부른다(안 그러면 이미 닫히는 레인에 만기가 들어간다).
// Stop 뒤에는 새 만기가 없어, 레인은 이미 들어온 만기까지만 소진하면 된다.
class TimerProcessor final : public Core::MessageProcessor
{
public:
    TimerProcessor(std::vector<Common::ZoneId> zoneIds,
                   const std::chrono::milliseconds tickInterval,
                   const std::chrono::milliseconds fanoutFlushInterval);
    ~TimerProcessor() override;

    [[nodiscard]] std::string_view Name() const override { return "Timer"; }
    void RegistHandler() override;

    // 전제: 레인이 Start 된 뒤에 부른다.
    void Start();

    // 여러 번 불려도 된다(소멸자도 부른다).
    void Stop();

    // 건너뛴 박자는 틱이 아예 돌지 않아 LagMs 에 안 나타나므로 부하 지표가 따로 찍는다. 어느 스레드에서 읽어도 된다.
    [[nodiscard]] int64_t TickBypassCount() const noexcept;

private:
    void OnTimerTick(const Core::OwnerId& owner, const TimerTickBody& body);
    void OnTimerFanoutFlush(const Core::OwnerId& owner);

    const std::vector<Common::ZoneId> _zoneIds;
    const std::chrono::milliseconds _tickInterval;
    const std::chrono::milliseconds _fanoutFlushInterval;

    std::unique_ptr<Core::RepeatingTimer> _tickTimer;
    std::unique_ptr<Core::RepeatingTimer> _fanoutFlushTimer;

    // 존마다(_zoneIds 순서). 틱 본문이 주소를 들고 가므로 만든 뒤 크기를 바꾸지 않는다.
    std::vector<ZoneTickGate> _gates;

    // 설정값이 아니라 이 값의 차이를 틱 간격으로 쓴다: 레인이 밀려 실제 간격이 길어지면 설정값으로는 세계가 느려진다.
    // 존마다 따로인 이유: 합친 박자의 시간은 다음에 넣는 그 존의 틱이 진다.
    std::vector<std::chrono::steady_clock::time_point> _lastPushedAt;

    uint64_t _tickCount{0};
};
