#pragma once

#include "Processor/WorldMsg.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"

#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

// 규약: 여기서 일을 하지 않는다. 스레드가 하나라 무거운 일은 다른 주기 작업을 전부 밀므로, 만기에 판정만 하고
// 실제 작업은 그 주인으로 원래 레인에 다시 넣는다(예: 만료 스윕이면 BASIC 에 playerId 주인으로).
// 만기 감시는 스레드풀 타이머(Core::RepeatingTimer)가 하고 콜백은 TIMER 레인에 메시지를 넣기만 한다.
// 전제: 타이머가 this 를 캡처하므로 Stop() 은 App 종료 때 레인을 세우기 전에 불러야 한다.
class TimerProcessor final : public Core::MessageProcessorBase
{
public:
    // 둘 다 App 이 소유하고 빌려 쓴다.
    TimerProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive);
    ~TimerProcessor() override;

    [[nodiscard]] std::string_view Name() const override { return "Timer"; }
    void RegistHandler() override;

    // 전제: 레인이 Start 된 뒤에 부른다.
    void Start();

    // 여러 번 불려도 안전하다(소멸자도 부른다).
    void Stop();

private:
    // 후보를 그 사람의 Gateway 단계 레인에 넣기만 한다: 클라이언트 패킷과 같은 두 단계를 타야 이미 줄 선 그 사람의
    // 패킷을 앞지르지 않는다. 끊기 판단은 그 사람 레인이 다시 본다.
    void OnKeepAliveTick(const Core::OwnerId& owner);

    // TIMER 레인이 없거나 KeepAlive 가 꺼져 있으면 비어 있다.
    Core::RepeatingTimer::UPtr _keepAliveTimer;

    PlayerManager::RwLocked& _playerManager;
    const KeepAlivePolicy& _keepAlive;
};
