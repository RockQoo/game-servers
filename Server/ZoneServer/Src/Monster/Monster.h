#pragma once

#include "Monster/MonsterBrain.h"
#include "Unit/Unit.h"

// 존이 띄우는 몬스터 한 마리. 주인(클라이언트)이 없고 DB 에 남지 않는다 -- 존이 뜰 때 만들고 존과 같이 사라진다.
//
// **unitId 는 RUID 로 발급한다**(플레이어 unitId = playerId 도 RUID 라 한 공간에서 겹치지 않는다).
//
// 판단은 MonsterBrain 이 하고, 이 클래스는 두뇌가 쓰는 세계(IMonsterWorld)를 존 위에 이어 준다.
//
//   _brain   TICK 레인(자기 틱) 전용. 어그로만 때린 쪽 레인이 원자 변수로 쓴다
class Monster final : public Unit
{
public:
    Monster(const Common::UnitId unitId, const Common::ZoneId zoneId, const Common::Position home,
            const MonsterSpec& spec = kMonsterSpec);

    // **TICK 레인에서 다른 유닛과 동시에 불린다.** 자기 위치만 바꾸고, 남에게는 공격(원자 HP)만 한다.
    void Tick(const UnitTickContext& context) override;

    void OnAttacked(const Common::UnitId attackerId) noexcept override { _brain.OnAttacked(attackerId); }

    [[nodiscard]] EMonsterActivity GetLastActivity() const noexcept { return _lastActivity; }
    [[nodiscard]] const MonsterBrain& GetBrain() const noexcept { return _brain; }

private:
    MonsterBrain _brain;
    EMonsterActivity _lastActivity{EMonsterActivity::Idle};
};
