#include "pch.h"
#include "Zone/LootSpawner.h"

#include "Loot/Loot.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Base/RUID.h"

namespace
{
    // 골드와 아이템이 한 점에 겹치지 않게 조금 비켜 놓는다(클라이언트에서 둘 다 보이고, 따로 주울 수 있다).
    constexpr float kItemOffset = 0.8f;
}

LootSpawner::DropSpec LootSpawner::DropOf(const Common::EMonsterKind kind) noexcept
{
    switch (kind)
    {
    case Common::EMonsterKind::Chicken: return {3, EItemType::Feather};
    case Common::EMonsterKind::Cat:     return {6, EItemType::Fur};
    case Common::EMonsterKind::Bear:    return {12, EItemType::Claw};
    default:                            return {1, EItemType::None};
    }
}

void LootSpawner::Drop(const Common::EMonsterKind kind, const Common::Position position, const Clock::time_point now)
{
    const auto spec = DropOf(kind);
    Spawn(position, EItemType::None, spec.gold, now);

    if (spec.item != EItemType::None && std::bernoulli_distribution(_config.itemChance)(_random))
    {
        Spawn(Common::Position{position.x + kItemOffset, position.y}, spec.item, 1, now);
    }
}

void LootSpawner::Tick(const Clock::time_point now)
{
    std::erase_if(_active, [&](const Active& active)
    {
        const auto unit = _zone.Units().FindUnit(active.unitId);
        if (!unit)
        {
            return true;   // 누가 주워 이미 빠졌다
        }
        if (now < active.expireAt)
        {
            return false;
        }

        // 줍기와 겹쳐도 한쪽만 이긴다 -- 줍는 쪽이 먼저 표시했으면 그쪽이 빼므로 여기서는 손대지 않는다.
        {
            auto loot = unit->Get<LootComponent>().WLock();
            if (loot->IsTaken())
            {
                return true;
            }
            loot->MarkTaken();
        }
        (void)_zone.Units().RemoveUnit(active.unitId);
        ++_expiredTotal;
        return true;
    });
}

void LootSpawner::Spawn(const Common::Position position, const EItemType itemType, const int32_t amount,
                        const Clock::time_point now)
{
    // 존 경계 밖으로 나가지 않게 담당 구간 안으로 당긴다(경계 너머는 다른 존이라 아무도 못 줍는다).
    const auto& def = _zone.GetDef();
    const Common::Position inside{std::clamp(position.x, def.xMin, def.xMax - 0.01f),
                                  std::clamp(position.y, def.yMin, def.yMax - 0.01f)};

    const Common::UnitId unitId{Core::Ruid::Create()};
    _zone.Units().AddUnit(std::make_shared<Loot>(unitId, _zone.GetZoneId(), inside, itemType, amount));
    _active.push_back(Active{unitId, now + _config.lifetime});
    ++_droppedTotal;
}
