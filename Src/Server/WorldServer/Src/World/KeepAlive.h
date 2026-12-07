#pragma once

#include "App/WorldConfig.h"
#include "World/PlayerInfo.h"

// 조용히 죽은 클라이언트 연결을 고르는 판정(무패킷 시간 초과). **판단은 World 가 하고, Gateway 는 지시를 받아 소켓만 닫는다.**
//
//   접속(G2WClientConnected)                  PlayerInfo 가 접속 시각으로 시작한다(로그인 전 연결도 센다)
//   클라이언트 패킷(C2WPing·C2Z·C2W 무엇이든)  BasicProcessor::HandleFromClient 가 PlayerInfo::TouchReceive
//   로그인의 결말(실패 응답·인증 확정 직전)     LoginProcessor 가 다시 센다(DB 가 느려도 결말 직후 끊지 않게)
//   검사 주기마다(TIMER 레인)                  TimerProcessor::OnKeepAliveTick 이 전원을 훑어 IsExpired 인 사람을 그 사람의 Gateway 단계 레인으로
//   Gateway 단계 레인(BASIC, Gateway 세션 id)  BasicProcessor::OnKeepAliveCandidate 가 그 사람 레인으로 넘긴다 -- 클라이언트 패킷과 같은 두 단계라
//                                             이미 받아 줄 선 그 사람의 패킷을 앞지르지 않는다(2차 리뷰 C1-02)
//   그 사람 레인(BASIC, 로그인 전 clientSessionId / 뒤 playerId)
//                                             BasicProcessor::OnKeepAliveExpired 가 고를 때의 접속(clientSessionId)을 찾아 같은 판정을 다시 하고
//                                             Gateway 에 W2GDisconnectClient(같은 계정이 다시 들어와도 옛 접속을 끊는다, 2차 리뷰 C1-01)
//   Gateway                                   그 세션 Close -> 평소 끊김 길(G2WClientDisconnected -> 로그인 전이면 바로 지움, 뒤면 두 단계 퇴장)
//
// 시계를 바꿔 끼울 수 있다 -- 테스트는 가짜 시계로 13초를 기다리지 않고 넘긴다. 처리기 셋(Basic·Login·Timer)이 같은 객체를 빌려 쓰고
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

    // **검사 대상은 World 에 등록된 연결 전부(로그인 전·로비·존 안)이고, 떠나는 중이거나 이미 끊기를 지시한 사람은 뺀다**(리뷰 C1-01).
    // Gateway 는 접속 직후 첫 패킷 하나만 보므로, 첫 패킷(ping 하나, 실패한 로그인 하나) 뒤 조용한 로그인 전 연결은 여기서 끊는다.
    // 떠나는 중인 사람은 이미 끊긴 연결이라 지시할 것이 없다. 마지막 수신이 timeout 이상 지났으면 참.
    //
    // 로그인 DB 왕복 중(loginInProgress)인지는 그 사람 레인 전용 값이라 여기서 보지 않는다 -- 그 사람 레인이 다시 볼 때 거른다
    // (BasicProcessor::OnKeepAliveExpired). TIMER 는 이 판정 전에 인증 플래그를 먼저 읽어 레인을 고른다(PlayerInfo::TouchReceive 주석).
    [[nodiscard]] bool IsExpired(const PlayerInfo& player, const std::chrono::steady_clock::time_point now) const noexcept
    {
        return IsEnabled() && !player.IsLeaving() && !player.IsDisconnectRequested()
            && now - player.GetLastReceive() >= _settings.timeout;
    }

private:
    const KeepAliveSettings _settings;
    const Clock _clock;
};
