#pragma once

#include "Server/Core/Src/Pipeline/Types.h"
#include "Server/Common/Src/Ids.h"

// 담당 존마다 처리기가 네 벌 있다.
struct ZoneLaneTarget final
{
    Core::ProcessorId lb{};         // World 링크 수신구. 봉투만 까고 넘긴다
    Core::ProcessorId basic{};      // 판단·예약 + 입·퇴장
    Core::ProcessorId tick{};       // 적분·경계 판정·만기
    Core::ProcessorId broadcast{};  // 팬아웃 전송

    // 존 서수 그대로다: 존마다 TICK 레인이 하나라 한 존의 틱이 밀려도 다른 존의 박자가 안 밀린다.
    Core::OwnerId tickOwner{};

    // zoneId 그대로 쓰고 해시를 켠다: 존 번호가 드문드문해 해시를 끄면 한쪽 레인으로 몰린다(TICK 과 반대).
    Core::OwnerId broadcastOwner{};
};

// 주인(존 서수 0..N-1)과 해시 끔이 짝이다: owner % N == owner 라 존마다 레인 하나. 해시를 켜면 두 존의 틱이 한 스레드로 합쳐질 수 있다.
[[nodiscard]] constexpr size_t TickLaneCount(const size_t zoneCount) noexcept
{
    return zoneCount;
}

// 서수는 저장하지 않고 담당 목록 순서에서 파생시킨다(두 군데 적으면 갈린다). 담당 존이 1, 3 이어도 서수는 0, 1 이다.
[[nodiscard]] constexpr Core::OwnerId ZoneTickOwner(const size_t ordinal) noexcept
{
    return Core::OwnerId{static_cast<int64_t>(ordinal)};
}

// 프로세서 id 는 등록 순서로 정해지는 런타임 값이라 여기 보관하고, 보내는 쪽은 받는 쪽 객체를 모른 채 이것만 본다.
// 전제: 기동 때 ZoneApp 이 한 번 채우고 그 뒤 레인 스레드는 읽기만 한다(그래서 잠금이 없다).
struct ZoneProcessorIds final
{
    // 프로세스에 하나. 만기만 판정하고 실제 일은 해당 레인으로 되돌린다.
    Core::ProcessorId timer{};

    std::unordered_map<Common::ZoneId, ZoneLaneTarget> zones;

    // 없는 존이면 무효 id 를 돌려준다: 그대로 PushMsg 하면 MessageProducer 가 경고를 남기고 버려 조용히 사라지지 않는다.
    [[nodiscard]] ZoneLaneTarget ZoneTarget(const Common::ZoneId zoneId) const
    {
        const auto found = zones.find(zoneId);
        return found == zones.end() ? ZoneLaneTarget{} : found->second;
    }
};

[[nodiscard]] ZoneProcessorIds& Ids();
