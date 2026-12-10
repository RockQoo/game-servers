// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/bot.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <array>
#include <cstdint>

namespace Common
{
    // 그 접속을 누가 조종하나. World 가 로그인 때 정하고(클라이언트가 스스로 정할 수 없다) W2ZEnterZone 으로 존에 넘긴다.
    // 존은 None 이 아닌 접속의 상태 알림(C2ZBotState)만 받는다.
    enum class EBotKind : uint8_t
    {
        // 사람이 조종한다
        None = 0,
        // 오프라인 모드. 유저가 접속을 끊은 뒤 BotServer 가 일회용 토큰으로 들어와 대신 조종한다(머리 위 "[오프라인]")
        Offline = 1,
        // 개발 봇. BotServer 설정(bot.cfg dev_bots.*)의 계정으로 일반 로그인한 봇(머리 위 "[봇]")
        Dev = 2,
    };

    // EBotKind 의 값 전부(선언 순서). yml 에 값을 더하면 이 목록도 같이 늘어난다.
    inline constexpr std::array kEBotKindValues{EBotKind::None, EBotKind::Offline, EBotKind::Dev};

    // 받은 값(와이어·DB·csv)이 정의 안인지. 값을 더하면 같이 늘어나 손으로 따라 고칠 곳이 없다.
    [[nodiscard]] constexpr bool IsKnown(const EBotKind value) noexcept
    {
        switch (value)
        {
        case EBotKind::None:
        case EBotKind::Offline:
        case EBotKind::Dev:
            return true;
        }
        return false;
    }

    // 봇이 지금 하는 일 = 봇 행동 트리(BotServer BotBrain)의 맨 위 가지 하나. 값 순서가 트리의 우선순위다(작은 값을 먼저 검사한다) --
    // 클라이언트 봇 패널이 이 순서대로 세로 목록을 그리고 지금 가지에 불을 켠다. 가지를 늘리거나 순서를 바꾸면 트리와 같이 고친다.
    // 머리 위 이름표 옆에도 보인다. 봇이 바뀔 때만 알린다(C2ZBotState).
    enum class EBotState : uint8_t
    {
        // 봇이 아니거나 아직 알리지 않았다
        None = 0,
        // 쓰러졌다. 서버의 자동 부활을 기다린다
        Dead = 1,
        // HP 가 낮아 멈춰 쉬는 중
        Resting = 2,
        // 가까운 룻을 주우러 가는 중
        Looting = 3,
        // 가까운 몬스터와 싸우는 중
        Hunting = 4,
        // 경로 다음 지점으로 이동 중
        Moving = 5,
    };

    // EBotState 의 값 전부(선언 순서). yml 에 값을 더하면 이 목록도 같이 늘어난다.
    inline constexpr std::array kEBotStateValues{EBotState::None, EBotState::Dead, EBotState::Resting, EBotState::Looting, EBotState::Hunting, EBotState::Moving};

    // 받은 값(와이어·DB·csv)이 정의 안인지. 값을 더하면 같이 늘어나 손으로 따라 고칠 곳이 없다.
    [[nodiscard]] constexpr bool IsKnown(const EBotState value) noexcept
    {
        switch (value)
        {
        case EBotState::None:
        case EBotState::Dead:
        case EBotState::Resting:
        case EBotState::Looting:
        case EBotState::Hunting:
        case EBotState::Moving:
            return true;
        }
        return false;
    }
}
