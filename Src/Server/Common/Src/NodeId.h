#pragma once

#include <cstdint>
#include <optional>

namespace Common
{
    // RUID 노드 번호 대역(Core::Ruid::Init 에 넘기는 값). **프로세스마다 달라야 하고, 겹치면
    // 서로 같은 id를 발급한다** -- 그래서 "알아서 다른 값"이 아니라 대역으로 못박는다.
    //
    //   0          예약(Core::kNodeIdReserved). 초기화를 빠뜨린 프로세스를 잡는 값
    //   1   ~ 99   WorldServer   (World 1번 = 1, 2번 = 2, ...)
    //   100 ~ 199  ZoneServer    (100 + (채널-1) x 10 + 담당 최소 zoneId, ZoneNodeId)
    //   254        시드/도구 예약 -- Src/Server/Sql/seed.sql 이 T-SQL 로 만드는 id 가 여기에 들어간다.
    //              실행 중인 어느 프로세스도 이 번호를 쓰지 않으므로, 시드 id 와 실제 발급
    //              id 는 **시각이 겹쳐도** 절대 충돌하지 않는다
    //   255 ~ 1023 미사용(10비트라 여유가 있다). 대역을 넓힐 때 여기서 가져다 쓴다
    //
    // 대역을 나눈 이유: 예전에는 World가 0, Zone이 담당 최소 zoneId를 그대로 썼는데, World를
    // 여러 대로 늘리면 World 1번과 Zone 1번이 같은 번호가 되어 조용히 겹친다.
    //
    // Core 가 아니라 여기 있는 이유: Core 의 RUID 는 비트 배치(시각·노드·시퀀스)만 알고, 어떤
    // 서버가 있는지는 모른다. 서버 종류는 이 게임의 구성이다.
    inline constexpr uint32_t kNodeIdWorldBegin = 1;
    inline constexpr uint32_t kNodeIdZoneBegin = 100;
    inline constexpr uint32_t kNodeIdSeed = 254;

    // Zone 대역 안에서 채널마다 10칸씩 쓴다. **채널이 다르면 같은 존 목록을 맡으므로**(1채널 "1,2", 2채널 "1,2")
    // 담당 최소 zoneId 만으로는 두 프로세스가 같은 번호가 된다 -- 우편 id 가 겹친다.
    inline constexpr uint32_t kZoneNodeIdsPerChannel = 10;
    inline constexpr uint32_t kNodeIdZoneEnd = 199;

    // 범위를 벗어나면 nullopt. 호출부(Zone main)가 기동을 거절한다.
    [[nodiscard]] constexpr std::optional<uint32_t> ZoneNodeId(const uint16_t channel, const uint32_t minZoneId) noexcept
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
