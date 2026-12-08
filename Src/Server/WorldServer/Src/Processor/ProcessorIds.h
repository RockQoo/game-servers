#pragma once

#include "Server/Core/Src/Pipeline/Types.h"

// 프로세서 id 는 등록 순서로 정해지는 런타임 값이라 여기 보관한다(보내는 쪽은 받는 쪽 객체를 몰라도 된다).
// 전제: 기동 때 WorldApp 이 한 번 채우고 그 뒤 레인 스레드는 읽기만 한다. 채우기 전 PushMsg 는 경고 후 버려진다.
struct WorldProcessorIds final
{
    Core::ProcessorId network{};     // NETWORK 레인 -- 송신 전담
    Core::ProcessorId main{};        // BASIC -- 게이트웨이 수신구 + 플레이어 콘텐츠
    Core::ProcessorId login{};       // BASIC -- 인증 + 플레이어 자동 생성
    Core::ProcessorId zoneStream{};  // BASIC -- 존 커넥션 수신구
    Core::ProcessorId db{};          // DB
    Core::ProcessorId timer{};       // TIMER
};

[[nodiscard]] WorldProcessorIds& Ids();
