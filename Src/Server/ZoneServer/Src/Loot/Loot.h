#pragma once

#include "Loot/LootComponent.h"
#include "Unit/Unit.h"

// 몬스터가 죽은 자리에 떨어진 골드나 아이템 하나. 주인이 없고 DB 에 남지 않는다 -- 주운 사람의 지갑·가방에
// 들어간 뒤에야 UnitOfWork 로 DB 에 남는다.
//
// 유닛이라 시야(AOI)를 그대로 탄다: 보이기 시작하면 출현, 주워지거나 시간이 지나 빠지면 사라짐이 나간다.
// 채우는 칸: 이동(Unit, 움직이지 않는다), 룻. 전투 칸이 없어 공격 대상이 되지 않는다.
class Loot final : public Unit
{
public:
    Loot(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position position,
         const EItemType itemType, const int32_t amount)
        : Unit(unitId, Unit::EType::Loot, zoneId, position.x, position.y)
        , _itemType(itemType)
    {
        AddComponent<LootComponent>(itemType, amount);
    }

    // 클라이언트가 고를 모양: 0 = 골드, 그 밖 = 아이템 종류.
    [[nodiscard]] uint8_t GetVariant() const noexcept override { return static_cast<uint8_t>(_itemType); }

private:
    const EItemType _itemType;
};
