#pragma once

#include "Monster/MonsterAiComponent.h"
#include "Unit/Unit.h"

// unitId 는 RUID 다: 플레이어 unitId(= playerId)도 RUID 라 한 공간에서 겹치지 않는다.
// 같은 객체를 되살리지 않는다: 죽으면 컨테이너에서 빠지고 같은 자리에 새 unitId 로 새 객체가 선다(MonsterSpawner).
class Monster final : public Unit
{
public:
    using SPtr = std::shared_ptr<Monster>;

    Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
            const MonsterSpec& spec = kMonsterSpec);

    // 만든 뒤 바뀌지 않아 잠금 없이 읽는다.
    [[nodiscard]] const MonsterSpec& GetSpec() const noexcept { return _spec; }
    [[nodiscard]] uint8_t GetVariant() const noexcept override { return _spec.templateId; }

private:
    const MonsterSpec _spec;
};
