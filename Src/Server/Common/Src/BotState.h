#pragma once

#include "Server/Common/Gen/Bot.h"   // EBotKind·EBotState(원본 Schema/bot.yml)

// 받은 값이 정의 안인지 보는 곳은 여기 하나다(Zone 의 상태 알림 받기, 고스트 알림 넘기기).
// 봇 가지(EBotState)나 종류를 늘리면 같이 고친다:
//   0) Shared/Schema/bot.yml → Scripts/codegen.ps1
//   1) 이 파일 kLastBotKind·kLastBotState -- 빠지면 새 값의 알림을 Zone 이 "모르는 값"으로 버린다
//   2) BotServer BotBrain 트리, 클라이언트 Net/BotDisplay.cs 의 StateName
namespace Common
{
    inline constexpr EBotKind kLastBotKind = EBotKind::Dev;
    inline constexpr EBotState kLastBotState = EBotState::Moving;

    [[nodiscard]] constexpr bool IsKnownBotKind(const EBotKind kind) noexcept { return kind <= kLastBotKind; }
    [[nodiscard]] constexpr bool IsKnownBotState(const EBotState state) noexcept { return state <= kLastBotState; }
}
