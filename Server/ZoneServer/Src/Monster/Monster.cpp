#include "pch.h"
#include "Monster/Monster.h"

#include "Unit/CombatComponent.h"

Monster::Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
                 const MonsterSpec& spec)
    : Unit(unitId, Unit::EType::Monster, zoneId, home.x, home.y)
    , _spec(spec)
{
    // 테스트 몹(dummy)은 죽지 않는다 -- 경계에 세워 두고 계속 때려 보는 과녁이다.
    AddComponent<CombatComponent>(spec.maxHp, std::nullopt, spec.ai == EMonsterAi::Dummy);
    AddComponent<MonsterAiComponent>(home, spec);
}
