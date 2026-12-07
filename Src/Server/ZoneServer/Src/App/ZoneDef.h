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

// 요청 하나·모델 하나의 상한(zone.cfg move.max_step·mail.max_count·bag.max_stack·mail.duration_min_sec·mail.duration_max_sec).
// 설정(ZoneConfig::limits)이 채워 존(Zone::SetLimits)에 넘기고, 그 존의 요청 처리가 꺼내 모델 함수에 인자로 준다.
// **기본값은 여기에만 적는다** -- 설정을 읽는 쪽이 이 값을 그대로 fallback 으로 넘기고, 존과 테스트도 이 기본값으로 돈다.
struct ZoneLimits
{
    // 이동 요청 하나가 옮길 수 있는 최대 거리(월드 단위). 존 한 변(200)의 절반이라 한 번에 존 하나를 건너뛰지 못한다(MoveComponent).
    float maxMoveStep{100.0f};

    // 우편함 한 개가 가질 수 있는 통 수(MailModel::AddMail). 이것만으로는 프레임 상한(Common::kMaxFrameBodyBytes)을 보장하지 못한다 --
    // 한 통이 최대 1180 바이트라 기본 100 통은 들지만 888 통을 넘게 올리면 넘는다. 그래서 World 가 W2ZEnterZone 본문을 만들 때 **바이트 예산으로 한 번 더 잘라낸다**.
    size_t maxMailCount{100};

    // 묶음 하나의 최대 개수(BagModel::AddItem). 묶음이 가득 차면 같은 종류라도 새 묶음(새 itemId)을 만든다(칸 수 kMaxBagSlots 는 Gen/Limit.h).
    int32_t maxItemStack{999};

    // 우편 유효 기간(초). 클라이언트가 보낸 값을 그대로 현재 시각에 더하므로, 하한이 없으면
    // 0이나 음수로 "만들자마자 만료되는 우편"이, 상한이 없으면 int64 덧셈 오버플로가 생긴다(설정이 상한의 상한을 막는다).
    int64_t mailDurationMinSec{1};
    int64_t mailDurationMaxSec{365LL * 24 * 60 * 60};

    [[nodiscard]] constexpr bool IsValidMailDuration(const int64_t durationSec) const noexcept
    {
        return durationSec >= mailDurationMinSec && durationSec <= mailDurationMaxSec;
    }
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
