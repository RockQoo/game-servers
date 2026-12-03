#include "pch.h"
#include "Monster/Monster.h"

#include "Unit/CombatComponent.h"

Monster::Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
                 const MonsterSpec& spec)
    : Unit(unitId, Unit::EType::Monster, zoneId, home.x, home.y)
    , _kind(spec.kind)
{
    AddComponent<CombatComponent>(spec.maxHp, std::nullopt);
    AddComponent<MonsterAiComponent>(home, spec);
}
