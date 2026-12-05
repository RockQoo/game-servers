#pragma once

#include "Monster/MonsterAiComponent.h"
#include "Unit/Unit.h"

// 존이 띄우는 몬스터 한 마리. 주인(클라이언트)이 없고 DB 에 남지 않는다.
//
// **unitId 는 RUID 로 발급한다**(플레이어 unitId = playerId 도 RUID 라 한 공간에서 겹치지 않는다). 죽으면 시체로 잠시
// 남았다가 컨테이너에서 빠지고, 같은 자리에 **새 unitId 로 새 객체**가 선다(MonsterSpawner). 같은 객체를 되살리지 않는다.
//
// 채우는 칸: 이동(Unit), 전투(스스로 일어나지 않음), AI. 판단은 AI 컴포넌트가 하고 이 클래스는 칸을 채우기만 한다.
class Monster final : public Unit
{
public:
    Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
            const MonsterSpec& spec = kMonsterSpec);

    // 읽기 전용 수치(드롭 등). 만든 뒤 바뀌지 않으므로 잠금 없이 읽는다.
    [[nodiscard]] const MonsterSpec& GetSpec() const noexcept { return _spec; }
    [[nodiscard]] uint8_t GetVariant() const noexcept override { return _spec.templateId; }

private:
    const MonsterSpec _spec;
};
