#pragma once

#include <cstdint>
#include <optional>

namespace Common
{
    // RUID 노드 번호 대역. 프로세스마다 달라야 한다 -- 겹치면 같은 id 를 발급한다.
    //   0 예약(초기화 빠뜨림을 잡는다) / 1~99 World / 100~199 Zone(ZoneNodeId)
    //   254 시드·도구(Src/Server/Sql/seed.sql) -- 실행 중인 프로세스가 안 쓰므로 시각이 겹쳐도 충돌 없음 / 255~1023 미사용
    inline constexpr uint32_t kNodeIdWorldBegin = 1;
    inline constexpr uint32_t kNodeIdZoneBegin = 100;
    inline constexpr uint32_t kNodeIdSeed = 254;

    // 채널마다 10칸: 채널이 다르면 같은 존 목록을 맡으므로 최소 zoneId 만으로는 번호가 겹친다(우편 id 가 겹친다).
    inline constexpr uint32_t kZoneNodeIdsPerChannel = 10;
    inline constexpr uint32_t kNodeIdZoneEnd = 199;

    // nullopt 이면 호출부(Zone main)가 기동을 거절한다.
    [[nodiscard]] constexpr std::optional<uint32_t> ZoneNodeId(const uint16_t channel,
                                                               const uint32_t minZoneId) noexcept
    {
        if (channel == 0 || minZoneId == 0 || minZoneId >= kZoneNodeIdsPerChannel)
        {
            return std::nullopt;
        }
        const uint32_t nodeId = kNodeIdZoneBegin + (channel - 1u) * kZoneNodeIdsPerChannel + minZoneId;
        return nodeId <= kNodeIdZoneEnd ? std::optional<uint32_t>{nodeId} : std::nullopt;
    }
    static_assert(ZoneNodeId(1, 1) == 101u && ZoneNodeId(1, 3) == 103u, "1채널은 예전 번호 그대로");
    static_assert(ZoneNodeId(2, 1) == 111u);
    static_assert(!ZoneNodeId(11, 1).has_value(), "Zone 대역(~199)을 넘는다");
}
