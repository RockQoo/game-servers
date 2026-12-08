#pragma once

#include <cstdint>

// id 타입은 Shared/Schema/ids.yml → Gen/Ids.h 다. 이 파일은 값만 둔다.
// 밑 타입: RUID 로 발급하는 것은 int64(DB BIGINT), 사람이 정하는 작은 번호(존 등)는 uint32.
// 유효하지 않은 값은 전부 0이다(기본 생성 = 무효). RUID 는 노드 0 이 예약이라(Ruid::Init 거부) 0 이 나오지 않는다.
#include "Server/Common/Gen/Ids.h"

namespace Common
{
    inline constexpr ChannelId kFirstChannel{1};
}
