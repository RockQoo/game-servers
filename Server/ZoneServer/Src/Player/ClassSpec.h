#pragma once

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/Combat.h"

// 직업 하나의 수치(Data/classes.csv 한 줄). Player 가 만들 때 값으로 받아 끝까지 들고 있는다(Monster 의 MonsterSpec 과 같은 모양).
//
//   최대 HP     CombatComponent 의 maxHp
//   이동 속도   서버는 아직 걸음 상한으로 보지 않는다(MoveComponent 의 kMaxMoveStep). 클라이언트·봇이 같은 csv 에서 읽어 걷는다
//   기본 공격   이 직업이 쓰는 기술 하나(attackSkill)와 그 수치. 다른 기술 요청은 UnknownSkill 로 거절한다(CombatComponent::HandleAttack)
//
// 스킬 체계(skills.csv)가 생기면 기본 공격은 "직업의 1번 스킬"로 옮겨 간다. 지금은 직업마다 기본 공격 하나뿐이다.
struct ClassSpec
{
    using Key = Common::ECharacterClass;   // GetGameData().Get<ClassSpec>(class)

    Common::ECharacterClass classId{Common::ECharacterClass::Knight};
    int32_t maxHp{100};
    float moveSpeed{30.0f};
    Common::ESkill attackSkill{Common::ESkill::Melee};
    Common::SkillSpec attack{5.0f, 600, 20};
};

// 테이블 없이 플레이어 하나를 세우는 테스트의 기본값(직업 도입 전 플레이어 수치 그대로: HP 100, 근거리 5·600ms·20).
inline constexpr ClassSpec kClassSpec{};
