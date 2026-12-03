#include "pch.h"
#include "Zone/MonsterSpawner.h"

#include "Monster/Monster.h"
#include "Unit/CombatComponent.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Base/RUID.h"

void MonsterSpawner::AddSlot(const Common::EMonsterKind kind, const Common::Position home)
{
    auto& slot = _slots.emplace_back(Slot{kind, home});
    Spawn(slot);
}

void MonsterSpawner::Tick(const Clock::time_point now)
{
    for (auto& slot : _slots)
    {
        if (!slot.unitId.IsValid())
        {
            if (now >= slot.respawnAt)
            {
                Spawn(slot);
            }
            continue;
        }

        const auto unit = _zone.Units().FindUnit(slot.unitId);
        if (unit && !unit->IsDead())
        {
            continue;
        }
        if (unit && now - unit->Get<CombatComponent>()->GetDiedAt() < _timing.corpse)
        {
            continue;   // 시체로 남아 있는 중
        }

        // 시체를 치운다. 틱이 끝날 때 컨테이너가 실제로 빼고, 시야에서 사라짐이 나간다.
        if (unit)
        {
            (void)_zone.Units().RemoveUnit(slot.unitId);
            ++_despawnedTotal;
        }
        slot.unitId = {};
        slot.respawnAt = now + _timing.respawn;
    }
}

void MonsterSpawner::Spawn(Slot& slot)
{
    slot.unitId = Common::UnitId{Core::Ruid::Create()};
    _zone.Units().AddUnit(std::make_shared<Monster>(slot.unitId, _zone.GetZoneId(), slot.home, MonsterSpecOf(slot.kind)));
    ++_spawnedTotal;
}
