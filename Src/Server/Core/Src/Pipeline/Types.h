#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    // ProcessorId(어느 객체)와 OwnerId(어느 스레드)를 타입으로 가른다: 둘 다 정수면 자리를 바꿔 넣어도
    // 컴파일되고, 증상이 "엉뚱한 스레드에서 처리됨"이라 추적이 어렵다.

    // 프로세서 배열 인덱스(AddProcessor 가 돌려준다).
    struct ProcessorId final
    {
        int32_t value{-1};

        [[nodiscard]] constexpr bool IsValid() const noexcept { return value >= 0; }
    };

    // 직렬화 단위: 같은 값이면 같은 레인이다.
    struct OwnerId final
    {
        int64_t value{};
    };

    // 이 규칙의 정의는 여기 하나뿐이어야 한다: 레인 수로 나눈 락 없는 자료구조도 이 함수를 부른다(따로 계산하면
    // "같은 샤드인데 다른 레인"이 생겨 락 없는 맵에 두 스레드가 들어간다 -- 크래시 없이 조용히 깨진다).
    // shouldUseHash 끔 = 0부터 촘촘한 서수(1:1 보장, 해시는 오히려 겹치게 한다). 드문드문한 값(세션 id, playerId)은 켠다.
    [[nodiscard]] inline size_t LaneIndexOf(const OwnerId owner, const size_t laneCount,
                                            const bool shouldUseHash) noexcept
    {
        const auto key = shouldUseHash ? std::hash<int64_t>()(owner.value)
                                 : static_cast<size_t>(static_cast<uint64_t>(owner.value));
        return key % laneCount;
    }

    // 레인 하나 = 스레드 풀 하나 + 프로세서 목록 하나. 게임 개념이 아니라 메시지가 거치는 단계라 Core 에 있다(불변 규칙 1).
    // NETWORK 레인은 일부러 없다: 세션의 수신·송신 완료·종료가 이미 I/O 스레드 하나에서만 돈다(IoWorker) -- 레인을 얹으면 주인이 두 겹이 된다.
    // 선언 순서 = 흐름 순서 = 종료 순서(앞 단계를 먼저 끊어야 뒤 단계가 밀린 것을 마저 처리한다).
    // 알려진 문제: TIMER 는 흐름상 맨 앞인데 선언은 맨 뒤다. 앱이 TimerProcessor::Stop 을 먼저 부르고 레인이 InFlight 0 까지
    // 남아서, 드레인이 kDrainTimeout 을 넘길 때만 만기가 갈 곳을 잃는다.
    enum class EProducerType : uint8_t
    {
        // 수신 1차 처리 -- 껍질을 까고 주인을 찾아 다음 레인으로 넘긴다
        Lb,
        // 콘텐츠 본체. 판단하고 예약한다
        Basic,
        // 박자. 예약된 것을 실행한다
        Tick,
        // 발송 전담. 모아서 한꺼번에 내보낸다
        Broadcast,
        // 영속화. **이 레인만 블로킹을 허용한다**
        Db,
        // 만기 판정만. 일 자체는 등록한 레인으로 되돌린다
        Timer,
        Max,
    };

    // 그대로 스레드 이름(`Basic#0`)과 로그에 쓰인다.
    [[nodiscard]] inline std::string_view ToString(const EProducerType producerType)
    {
        switch (producerType)
        {
        case EProducerType::Lb:        return "Lb";
        case EProducerType::Basic:     return "Basic";
        case EProducerType::Tick:      return "Tick";
        case EProducerType::Broadcast: return "Broadcast";
        case EProducerType::Db:        return "Db";
        case EProducerType::Timer:     return "Timer";
        case EProducerType::Max:       break;
        }
        return "Unknown";
    }
}
