#pragma once

#include "Monster/MonsterAiComponent.h"
#include "Unit/Unit.h"

// 존이 띄우는 몬스터 한 마리. 주인(클라이언트)이 없고 DB 에 남지 않는다 -- 존이 뜰 때 만들고 존과 같이 사라진다.
//
// **unitId 는 RUID 로 발급한다**(플레이어 unitId = playerId 도 RUID 라 한 공간에서 겹치지 않는다).
//
// 채우는 칸: 이동(Unit), 전투(스스로 일어나지 않음), AI. 판단은 AI 컴포넌트가 하고 이 클래스는 칸을 채우기만 한다.
class Monster final : public Unit
{
public:
    Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
            const MonsterSpec& spec = kMonsterSpec);
};
