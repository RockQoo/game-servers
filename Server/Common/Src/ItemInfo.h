#pragma once

#include <cstdint>

#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/Ids.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 가방의 아이템 묶음(스택) 하나. **World와 Zone이 같은 타입을 쓴다**(MailInfo와 같은 근거) --
    // DB에서 읽어 World가 캐시하고, W2ZEnterZone에 실려 Zone으로 가고, UnitOfWork 스트림으로 돌아온다.
    //
    // itemId 는 묶음이 **처음 생길 때만** 발급하는 RUID 다. 같은 종류를 더 주우면 count 만 는다.
    struct ItemInfo
    {
        ItemId itemId{};
        EItemType itemType{};
        int32_t count{};

        SERIALIZE_FIELDS(itemId, itemType, count)

        // 기본 생성 = "값 없음". 새 묶음 태스크의 Prev 자리("그 묶음이 없었다")에 쓴다.
        [[nodiscard]] bool IsValid() const noexcept { return itemId.IsValid(); }
    };
}
