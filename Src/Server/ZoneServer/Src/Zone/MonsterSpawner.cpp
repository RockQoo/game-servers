#include "pch.h"
#include "Zone/MonsterSpawner.h"

#include "Monster/Monster.h"
#include "Unit/CombatComponent.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

void MonsterSpawner::AddSlot(const MonsterSpec& spec, const Common::Position home,
                             const std::optional<std::chrono::milliseconds> respawn,
                             const std::optional<std::chrono::milliseconds> corpse)
{
    auto& slot = _slots.emplace_back(Slot{.spec = &spec, .home = home, .respawn = respawn, .corpse = corpse});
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
        // 시체 0 이어도 죽은 그 틱(죽은 시각 == now)에는 남긴다: 그 틱 고스트 조각에 시체가 빠지면 옆 존이 처치 통지를 버린다.
        // 재현: SlotWithZeroCorpseKeepsTheCorpseForTheTickItWasKilledInByResolve, ZeroCorpseMonsterKilledInTheBandShowsItsKillAcrossTheBoundary
        const auto corpse = std::max<Clock::duration>(slot.corpse.value_or(_timing.corpse), Clock::duration{1});
        if (unit && now - unit->Get<CombatComponent>()->GetDiedAt() < corpse)
        {
            continue;   // 시체로 남아 있는 중
        }

        // 틱이 끝날 때 컨테이너가 실제로 빼고 시야에서 사라짐이 나간다.
        if (unit)
        {
            (void)_zone.Units().RemoveUnit(slot.unitId);
            ++_despawnedTotal;
        }
        slot.unitId = {};
        slot.respawnAt = now + slot.respawn.value_or(_timing.respawn);
    }
}

void MonsterSpawner::Spawn(Slot& slot)
{
    slot.unitId = Common::UnitId{Core::Ruid::Create()};
    Core::CountAlloc(Core::EAllocSite::Entity);   // 몬스터 하나(컴포넌트 칸 포함)
    (void)_zone.Units().AddUnit(std::make_shared<Monster>(slot.unitId, _zone.GetZoneId(), slot.home, *slot.spec));
    ++_spawnedTotal;
}
