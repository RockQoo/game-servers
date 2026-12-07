#pragma once

#include "Processor/WorldMsg.h"
#include "World/KeepAlive.h"
#include "World/PlayerManager.h"

#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

// TIMER 레인에서 도는 프로세서. 주기 작업의 **만기만** 맡는다.
//
// **이 레인의 규약 -- 여기서 일을 하지 않는다.**
// 스레드가 하나뿐이라 무거운 작업을 여기서 하면 그동안 다른 주기 작업 전부가 밀린다. 그래서
// 만기가 오면 판정만 하고, 실제 작업은 **그 작업의 주인으로 원래 레인에 다시 넣는다**
// (예: 만료 스윕이면 BASIC 레인에 playerId를 주인으로). 그 되돌리는 코드가 아직 없는 것은
// 붙일 주기 작업이 아직 없어서지, 여기서 해도 된다는 뜻이 아니다.
//
// **만기 감시는 Windows 스레드풀 타이머가 한다**(Core::RepeatingTimer). 콜백은 만기를 TIMER
// 레인에 메시지로 넣기만 하고 끝난다 -- 스레드풀 스레드에서 하는 일은 그 한 줄뿐이고, 만기 판정과
// 그 뒤 일은 레인에서 돈다.
//
// **수명**: 타이머가 this를 캡처하므로 Stop()이 App 종료 경로에서, **레인을 세우기 전에**
// 불려야 한다(안 그러면 이미 닫히는 레인에 만기가 들어간다).
class TimerProcessor final : public Core::MessageProcessor
{
public:
    // keepAlive: 무패킷 시간 초과 판정(시계·timeout·검사 주기). playerManager 와 함께 App 이 소유하고 여기는 빌려 쓴다.
    TimerProcessor(PlayerManager::RwLocked& playerManager, const KeepAlivePolicy& keepAlive);
    ~TimerProcessor() override;

    [[nodiscard]] std::string_view Name() const override { return "Timer"; }
    void RegistHandler() override;

    // 타이머를 건다(5분·1시간 + 무패킷 검사, 검사는 keepalive.timeout_ms 가 0 이면 걸지 않는다). **레인이 Start된 뒤에 부른다.**
    //
    // **만기 감시는 OS 타이머가 하고, 만기 뒤의 일만 TIMER 레인이 한다.** 시한 대기를 레인
    // 안에 직접 구현하지 않는 것은 OS 가 이미 그 일을 하기 때문이다 -- 우리가 더한 것은
    // 정책(드리프트 보정 · 밀린 회차 버리기)뿐이다.
    void Start();

    // 타이머를 멈춘다. 여러 번 불려도 안전하다(소멸자도 부른다).
    void Stop();

private:
    // 만기 뒤 실제로 도는 몸통. 둘 다 TIMER 레인에서 실행된다.
    void OnShortTick(const Core::OwnerId& owner);
    void OnLongTick(const Core::OwnerId& owner);

    // 무패킷 시간 초과 검사. 전원(로그인 전 연결 포함)을 훑어(PlayerManager::Snapshot) 판정(KeepAlivePolicy::IsExpired)에 걸린 사람마다
    // **그 사람의 Gateway 단계 레인(BASIC, owner = Gateway 세션 id)에 KeepAliveCandidate 를 넣기만 한다** -- 그 레인이 그 사람 레인
    // (BASIC, 로그인 전 clientSessionId / 뒤 playerId)에 KeepAliveExpired 로 넘기고(클라이언트 패킷과 같은 두 단계라 이미 줄 선 그 사람의
    // 패킷을 앞지르지 않는다), 거기서 같은 판정을 다시 본 뒤 끊기를 지시한다(이 레인의 규약: 사람 일은 사람 레인이 한다).
    void OnKeepAliveTick(const Core::OwnerId& owner);

    // 아직 붙은 주기 작업이 없어 간격은 여기 상수로 둔다. 쓰임이 정해지면 그때 config로
    // 올린다 -- 값 하나를 두 군데에 적지 않으려는 것이다.
    static constexpr std::chrono::minutes kShortInterval{5};
    static constexpr std::chrono::hours kLongInterval{1};

    // Start()에서 만들어진다. TIMER 레인이 없으면 둘 다 비어 있고 아무 일도 하지 않는다.
    std::unique_ptr<Core::RepeatingTimer> _shortTimer;
    std::unique_ptr<Core::RepeatingTimer> _longTimer;
    std::unique_ptr<Core::RepeatingTimer> _keepAliveTimer;

    PlayerManager::RwLocked& _playerManager;
    const KeepAlivePolicy& _keepAlive;

    // 만기 횟수. 레인이 밀리면 이 수가 벽시계와 어긋나므로 RepeatingTimer::BypassCount()와
    // 나란히 보면 박자를 못 지킨 것이 바로 보인다.
    uint64_t _shortTickCount{0};
    uint64_t _longTickCount{0};
};
