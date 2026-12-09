#include "pch.h"
#include "Zone/LootSpawner.h"

#include "Loot/Loot.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace
{
    // 한 점에 겹치지 않게 비켜 놓는다: 클라이언트에서 둘 다 보이고 따로 주울 수 있게.
    constexpr float kItemOffset = 0.8f;

    // drop_pick random 의 풀 = None 밖 전부(item.yml 에 아이템을 더하면 저절로 들어간다).
    static_assert(Common::kEItemTypeValues.front() == EItemType::None, "None 은 첫 값 하나뿐이어야 뒤를 풀로 쓴다");
    constexpr auto kRandomItems = std::span(Common::kEItemTypeValues).subspan<1>();
}

std::vector<Common::UnitId> LootSpawner::Drop(const MonsterSpec& spec, const Common::Position position, const Clock::time_point now)
{
    std::vector<Common::UnitId> dropped;
    if (spec.dropGold > 0)
    {
        dropped.push_back(Spawn(position, EItemType::None, spec.dropGold, now));
    }

    const auto item = spec.dropPick == EDropPick::Random
        ? kRandomItems[std::uniform_int_distribution<size_t>(0, kRandomItems.size() - 1)(_random)]
        : spec.dropItem;
    if (item != EItemType::None && std::bernoulli_distribution(static_cast<double>(spec.dropChance) / 100.0)(_random))
    {
        dropped.push_back(Spawn(Common::Position{position.x + kItemOffset, position.y}, item, 1, now));
    }
    return dropped;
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

        // 줍는 쪽이 먼저 표시했으면 그쪽이 빼므로 여기서는 손대지 않는다.
        if (!unit->Get<LootComponent>().WLock()->TryMarkTaken())
        {
            return true;
        }
        (void)_zone.Units().RemoveUnit(active.unitId);
        ++_expiredTotal;
        return true;
    });
}

Common::UnitId LootSpawner::Spawn(const Common::Position position, const EItemType itemType, const int32_t amount,
                        const Clock::time_point now)
{
    // 담당 구간 안으로 당긴다: 경계 너머는 다른 존이라 아무도 못 줍는다.
    const auto& def = _zone.GetDef();
    const Common::Position inside{std::clamp(position.x, def.xMin, def.xMax - 0.01f),
                                  std::clamp(position.y, def.yMin, def.yMax - 0.01f)};

    const Common::UnitId unitId{Core::Ruid::Create()};
    Core::CountAlloc(Core::EAllocSite::Entity);
    _zone.Units().AddUnit(std::make_shared<Loot>(unitId, _zone.GetZoneId(), inside, itemType, amount));
    _active.push_back(Active{unitId, now + _config.lifetime});
    ++_droppedTotal;
    return unitId;
}
