#pragma once

// 원본은 Shared/Schema/info.yml(Gen/Info.h). include 자리를 지키려고 남긴 파일이다.
#include "Server/Common/Gen/Info.h"

namespace Common
{
    // items.csv 의 id(ItemInfo::templateId). 룻 출현 variant(uint8)에도 실려 표는 255 까지만 쓴다.
    using ItemTemplateId = uint16_t;

    // 룻에서는 "아이템이 아니라 골드"(variant 0), 몬스터 드롭에서는 "없음".
    inline constexpr ItemTemplateId kNoItem = 0;
}
