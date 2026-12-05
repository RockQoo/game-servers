#pragma once

#include "Player/ClassSpec.h"

// 테스트의 직업 수치. 기본 플레이어(kTestClassSpec)는 직업 도입 전 수치 그대로(HP 100, 근거리 5·600ms·20 -- csv 기사와 다르다)이고,
// 원거리가 필요한 테스트는 kTestMage 로 세운다(원거리 20·1000ms·12 -- 직업 도입 전 원거리 기술 값).
// Player 생성자에는 기본 인자가 없으므로 테스트도 이 중 하나를 명시해 넘긴다.
namespace TestSupport
{
    inline constexpr ClassSpec kTestClassSpec{};

    inline constexpr Common::SkillSpec kTestRangedAttack{20.0f, 1000, 12};

    inline constexpr ClassSpec kTestMage{
        .classId = Common::ECharacterClass::Mage,
        .maxHp = 100,
        .moveSpeed = 30.0f,
        .attackSkill = Common::ESkill::Ranged,
        .attack = kTestRangedAttack,
    };

    // 판정(CombatResolver::Request)을 직접 부르는 테스트가 기술 번호로 수치를 고른다.
    [[nodiscard]] constexpr Common::SkillSpec TestSkillSpec(const Common::ESkill skill) noexcept
    {
        return skill == Common::ESkill::Melee ? kTestClassSpec.attack : kTestRangedAttack;
    }

    // GameData::LoadFromText 에 넣는 classes.csv. 직업이 다 있어야 읽힌다(ClassTable::Load).
    inline constexpr std::string_view kTestClassesCsv =
        "id,key,hp,move_speed,attack,attack_range,attack_cooldown_ms,attack_damage\n"
        "1,knight,150,30,melee,5,600,20\n"
        "2,mage,90,27,ranged,20,1000,15\n";
}
