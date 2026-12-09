#pragma once

#include "Loot/LootComponent.h"
#include "Unit/Unit.h"

// DB 에 남지 않는다: 주운 사람의 지갑·가방에 들어간 뒤에야 UnitOfWork 로 남는다.
// 유닛이라 시야(AOI) 출현·사라짐을 그대로 탄다. 전투 칸이 없어 공격 대상이 되지 않는다.
class Loot final : public Unit
{
public:
    Loot(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position position,
         const Common::ItemTemplateId templateId, const int32_t amount)
        : Unit(unitId, Unit::EType::Loot, zoneId, position.x, position.y)
        , _templateId(templateId)
    {
        AddComponent<LootComponent>(templateId, amount);
    }

    // 0 = 골드, 그 밖 = 아이템 번호(items.csv id, 255 까지).
    [[nodiscard]] uint8_t GetVariant() const noexcept override { return static_cast<uint8_t>(_templateId); }

private:
    const Common::ItemTemplateId _templateId;
};
