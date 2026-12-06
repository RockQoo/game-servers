#pragma once

#include "Server/Common/Src/Ids.h"

// 처치 즉시 지급(Docs/farming.html, zone.cfg loot.kill_grant). 처치자가 이 존 플레이어일 때 떨어진 룻을 바로 넣어 줄지.
// 설정(ZoneConfig)과 존(Zone::SetKillLootGrant)이 같이 쓰는 값이라 가벼운 이 헤더에 둔다.
enum class EKillLootGrant : uint8_t
{
    Off,       // 지금처럼 바닥에만(줍기)
    Reflect,   // 반사 처치로 죽인 것만
    All,       // 플레이어가 죽인 것 전부(기본)
};

// 이 존 서버 프로세스가 호스팅하는 존 하나의 정의. 좌표 범위는 Shared/Data/zones.csv(ZoneTable)에서, 채널은 실행 인자에서 온다.
// 여러 개를 나열하면 한 프로세스가 그만큼의 존을 동시에 담당한다 --
// ZoneConfig::zones 참고.
//
// 담당 구간은 x/y 양쪽을 갖는 사각형이다. y를 나중에 붙인 이유가 있어서 적어둔다: 처음에는
// 존이 x축 한 줄로만 늘어서서 y 검사가 필요 없었는데, 존을 격자로 배치하려면(1 2 / 3 4)
// y 경계도 존마다 달라야 한다. 필드를 나열하는 대신 이 구조체를 통째로 넘기는 이유는,
// 존 표(zones.csv)에 열이 늘면 여기에 필드가 더 붙기 때문이다(그때 생성자 시그니처를 다시 고치지 않아도 된다).
struct ZoneDef
{
    using Key = Common::ZoneId;   // GetGameData().Get<ZoneDef>(zoneId)

    Common::ZoneId zoneId;
    float xMin;
    float xMax;
    float yMin;
    float yMax;

    // 이 프로세스가 맡은 채널. 한 프로세스의 존은 모두 같은 채널이다(--channel=N, 기본 1).
    Common::ChannelId channel{Common::kFirstChannel};

    [[nodiscard]] constexpr bool Contains(const float x, const float y) const noexcept
    {
        return x >= xMin && x < xMax && y >= yMin && y < yMax;
    }
};
