#include "pch.h"
#include "Zone/MonsterSpawner.h"

#include "Monster/Monster.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

void MonsterSpawner::AddSlot(const MonsterSpec& spec, const Common::Position home,
                             const std::optional<std::chrono::milliseconds> respawn,
                             const std::optional<std::chrono::milliseconds> corpse)
{
    _slots.push_back(Slot{.spec = &spec, .home = home, .respawn = respawn, .corpse = corpse});
    Spawn(_slots.size() - 1);
}

void MonsterSpawner::OnKilled(const Common::UnitId unitId, const Clock::time_point diedAt)
{
    const auto found = _unitSlots.find(unitId);
    if (found == _unitSlots.end())
    {
        return;
    }
    const auto index = found->second;
    _unitSlots.erase(found);
    // 시체 0 이어도 죽은 그 틱(죽은 시각 == now)에는 남긴다: 그 틱 고스트 조각에 시체가 빠지면 옆 존이 처치 통지를 버린다.
    const auto& slot = _slots[index];
    PushDue(diedAt + std::max<Clock::duration>(slot.corpse.value_or(_timing.corpse), Clock::duration{1}), index);
}

void MonsterSpawner::Tick(const Clock::time_point now)
{
    // 때가 된 것을 먼저 다 꺼낸 뒤 처리한다: 이번 틱에 치운 자리의 다시 세울 시각(부활 0 이면 now)은 다음 틱부터 본다.
    _dueSlots.clear();
    while (!_dueEntries.empty() && _dueEntries.front().at <= now)
    {
        std::ranges::pop_heap(_dueEntries, std::ranges::greater{}, &Due::at);
        _dueSlots.push_back(_dueEntries.back().slot);
        _dueEntries.pop_back();
    }
    // 자리 순서대로: 같은 틱에 여럿이면 세우는 순서가 새 unitId 와 출현 알림 순서를 정한다.
    std::ranges::sort(_dueSlots);

    for (const auto index : _dueSlots)
    {
        auto& slot = _slots[index];
        if (!slot.unitId.IsValid())
        {
            Spawn(index);
            continue;
        }

        // 틱이 끝날 때 컨테이너가 실제로 빼고 시야에서 사라짐이 나간다.
        if (_zone.Units().TryRemoveUnit(slot.unitId))
        {
            ++_despawnedTotal;
        }
        slot.unitId = {};
        slot.respawnAt = now + slot.respawn.value_or(_timing.respawn);
        PushDue(slot.respawnAt, index);
    }
}

void MonsterSpawner::Spawn(const size_t index)
{
    auto& slot = _slots[index];
    slot.unitId = Common::UnitId{Core::Ruid::Create()};
    // 몬스터 하나(컴포넌트 칸 포함)
    Core::CountAlloc(Core::EAllocSite::Entity);
    (void)_zone.Units().TryAddUnit(std::make_shared<Monster>(slot.unitId, _zone.GetZoneId(), slot.home, *slot.spec));
    _unitSlots.emplace(slot.unitId, index);
    ++_spawnedTotal;
}

void MonsterSpawner::PushDue(const Clock::time_point at, const size_t slot)
{
    _dueEntries.push_back(Due{at, slot});
    std::ranges::push_heap(_dueEntries, std::ranges::greater{}, &Due::at);
}
