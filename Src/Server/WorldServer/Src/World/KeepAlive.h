#pragma once

#include "App/WorldConfig.h"
#include "World/PlayerInfo.h"

// 무패킷 시간 초과: 판단은 World, Gateway 는 지시받은 소켓만 닫는다(그 뒤는 평소 끊김 길).
// 시각은 접속·클라이언트 패킷마다(TouchReceive)·로그인 결말(DB 가 느려도 결말 직후 끊지 않게)에서 센다.
// TIMER 가 고른 후보는 클라이언트 패킷과 같은 두 단계(Gateway 단계 레인 -> 그 사람 레인)로 가야 이미 줄 선 그 사람의 패킷을
// 앞지르지 않고, 그 사람 레인은 고를 때의 접속(clientSessionId)으로 찾아야 같은 계정 재로그인 뒤 남은 옛 접속도 끊는다.
// 시계는 테스트가 가짜로 바꿔 끼운다. 만든 뒤 바뀌지 않아 어느 레인에서 읽어도 된다(전제: 시계 함수는 스레드 안전).
class KeepAlivePolicy
{
public:
    using UPtr = std::unique_ptr<KeepAlivePolicy>;
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    explicit KeepAlivePolicy(const KeepAliveSettings& settings, Clock clock = &std::chrono::steady_clock::now)
        : _settings(settings)
        , _clock(std::move(clock))
    {
    }

    [[nodiscard]] std::chrono::steady_clock::time_point Now() const { return _clock(); }
    [[nodiscard]] const KeepAliveSettings& Settings() const noexcept { return _settings; }

    // timeout 0 = 끈다.
    [[nodiscard]] bool IsEnabled() const noexcept { return _settings.timeout > std::chrono::milliseconds::zero(); }

    // 로그인 전 연결도 본다: Gateway 는 첫 패킷 하나만 보므로 그 뒤 조용한 로그인 전 연결은 여기서 끊는다.
    // isLoginInProgress 는 그 사람 레인 전용 값이라 여기서 안 보고 OnKeepAliveExpired 가 다시 볼 때 거른다.
    [[nodiscard]] bool IsExpired(const PlayerInfo& player,
                                 const std::chrono::steady_clock::time_point now) const noexcept
    {
        return IsEnabled() && !player.IsLeaving() && !player.IsDisconnectRequested()
            && now - player.GetLastReceive() >= _settings.timeout;
    }

private:
    const KeepAliveSettings _settings;
    const Clock _clock;
};
