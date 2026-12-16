#include "pch.h"
#include "Zone/LootSpawner.h"

#include "Loot/Loot.h"
#include "Zone/Zone.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace
{
    // 한 점에 겹치지 않게 비켜 놓는다: 클라이언트에서 둘 다 보이고 따로 주울 수 있게.
    constexpr float kItemOffset = 0.8f;
    // monsters.csv drop_chance 는 백분율이다.
    constexpr double kHundredPercent = 100.0;

}

std::vector<Common::UnitId> LootSpawner::Drop(const MonsterSpec& spec, const Common::Position position,
                                              const Clock::time_point now)
{
    std::vector<Common::UnitId> droppedIds;
    if (spec.dropGold > 0)
    {
        droppedIds.push_back(Spawn(position, Common::kNoItem, spec.dropGold, now));
    }

    const auto& poolItemIds = RandomPool();
    const auto item = spec.dropPick == EDropPick::Random
        ? (poolItemIds.empty()
               ? Common::kNoItem
               : poolItemIds[std::uniform_int_distribution<size_t>(0, poolItemIds.size() - 1)(_random)])
        : spec.dropItem;
    if (item != Common::kNoItem
        && std::bernoulli_distribution(static_cast<double>(spec.dropChance) / kHundredPercent)(_random))
    {
        droppedIds.push_back(Spawn(Common::Position{position.x + kItemOffset, position.y}, item, 1, now));
    }
    return droppedIds;
}

void LootSpawner::Tick(const Clock::time_point now)
{
    // 만기가 지난 앞부분만 본다. 만기 전에 주워 간 룻은 만기 때 아래 !unit 으로 빠진다(치우는 시각·순서는 전과 같다).
    const auto due = std::ranges::find_if(_activeLoots, [now](const Active& active) { return now < active.expireAt; });
    const auto kept = std::remove_if(_activeLoots.begin(), due, [&](const Active& active)
    {
        const auto unit = _zone.Units().FindUnit(active.unitId);
        if (!unit)
        {
            // 누가 주워 이미 빠졌다
            return true;
        }

        // 줍는 쪽이 먼저 표시했으면 손대지 않고 계속 센다: 커밋되면 그쪽이 빼고(위 !unit), 롤백되면 표시가 풀려 다음 틱에 치운다.
        if (!unit->Get<LootComponent>().WLock()->TryMarkTaken())
        {
            return false;
        }
        (void)_zone.Units().TryRemoveUnit(active.unitId);
        ++_expiredTotal;
        return true;
    });
    _activeLoots.erase(kept, due);
}

const std::vector<Common::ItemTemplateId>& LootSpawner::RandomPool()
{
    // 처음 쓸 때 채운다: 표를 읽기 전에 존을 세우는 테스트가 있다. TICK 전용이라 잠그지 않는다.
    if (!_randomPool && GameData::IsLoaded())
    {
        _randomPool.emplace();
        for (const auto& row : GetGameData().GetAll<ItemRow>())
        {
            if (row.itemType == EItemType::Material)
            {
                _randomPool->push_back(row.id);
            }
        }
    }
    static const std::vector<Common::ItemTemplateId> kEmptyItemIds;
    return _randomPool ? *_randomPool : kEmptyItemIds;
}

Common::UnitId LootSpawner::Spawn(const Common::Position position, const Common::ItemTemplateId templateId,
                                  const int32_t amount, const Clock::time_point now)
{
    // 담당 구간 안으로 당긴다: 경계 너머는 다른 존이라 아무도 못 줍는다.
    const auto& def = _zone.GetDef();
    const Common::Position inside{std::clamp(position.x, def.xMin, def.xMax - 0.01f),
                                  std::clamp(position.y, def.yMin, def.yMax - 0.01f)};

    const Common::UnitId unitId{Core::Ruid::Create()};
    Core::CountAlloc(Core::EAllocSite::Entity);
    (void)_zone.Units().TryAddUnit(std::make_shared<Loot>(unitId, _zone.GetZoneId(), inside, templateId, amount));
    // 수명이 하나라 보통은 맨 뒤다(now 가 거꾸로 가는 테스트만 가운데에 들어간다).
    const auto expireAt = now + _config.lifetime;
    _activeLoots.insert(std::ranges::upper_bound(_activeLoots, expireAt, {}, &Active::expireAt),
                        Active{unitId, expireAt});
    ++_droppedTotal;
    return unitId;
}
