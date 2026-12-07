#pragma once

#include "App/WorldConfig.h"
#include "World/PlayerInfo.h"

// 조용히 죽은 클라이언트 연결을 고르는 판정(무패킷 시간 초과). **판단은 World 가 하고, Gateway 는 지시를 받아 소켓만 닫는다.**
//
//   클라이언트 패킷(C2WPing·C2Z·C2W 무엇이든)  BasicProcessor::HandleFromClient 가 PlayerInfo::TouchReceive
//   검사 주기마다(TIMER 레인)                  TimerProcessor::OnKeepAliveTick 이 전원을 훑어 IsExpired 인 사람을 그 사람 레인으로
//   그 사람 레인(BASIC, owner = playerId)     BasicProcessor::OnKeepAliveExpired 가 같은 판정을 다시 하고 Gateway 에 W2GDisconnectClient
//   Gateway                                   그 세션 Close -> 평소 끊김 길(G2WClientDisconnected -> 두 단계 퇴장)
//
// 시계를 바꿔 끼울 수 있다 -- 테스트는 가짜 시계로 13초를 기다리지 않고 넘긴다. 처리기 둘(Basic·Timer)이 같은 객체를 빌려 쓰고
// App(또는 테스트 받침)이 소유한다. 만든 뒤 바뀌지 않으므로 어느 레인에서 읽어도 된다(시계 함수는 스레드 안전해야 한다).
class KeepAlivePolicy
{
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    explicit KeepAlivePolicy(const KeepAliveSettings& settings, Clock clock = &std::chrono::steady_clock::now)
        : _settings(settings)
        , _clock(std::move(clock))
    {
    }

    [[nodiscard]] std::chrono::steady_clock::time_point Now() const { return _clock(); }
    [[nodiscard]] const KeepAliveSettings& Settings() const noexcept { return _settings; }

    // timeout 0 = 끈다(검사 타이머를 걸지 않는다).
    [[nodiscard]] bool IsEnabled() const noexcept { return _settings.timeout > std::chrono::milliseconds::zero(); }

    // **검사 대상은 로그인을 마친 사람(로비·존 안)이고 아직 떠나는 중이 아닌 사람뿐이다.** 로그인 전 연결은 Gateway 의 접속 직후
    // 시간 초과가 맡고, 떠나는 중인 사람은 이미 끊긴 연결이라 지시할 것이 없다. 마지막 수신이 timeout 이상 지났으면 참.
    [[nodiscard]] bool IsExpired(const PlayerInfo& player, const std::chrono::steady_clock::time_point now) const noexcept
    {
        return IsEnabled() && player.IsAuthenticated() && !player.IsLeaving()
            && now - player.GetLastReceive() >= _settings.timeout;
    }

private:
    const KeepAliveSettings _settings;
    const Clock _clock;
};
