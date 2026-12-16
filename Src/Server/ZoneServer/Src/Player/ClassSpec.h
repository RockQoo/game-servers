#pragma once

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/Combat.h"

// Player 가 값으로 들어 표보다 오래 살아도 된다. 기술 수치는 ClassTable::PostLoad 가 skills.csv 에서 채운다.
// moveSpeed 는 서버 이동 예산(Unit/MoveValidator.h MoveBudget)이 쌓이는 속도다.
struct ClassSpec
{
    // GetGameData().Get<ClassSpec>(class)
    using Key = Common::ECharacterClass;

    // 테이블 없이 세우는 테스트의 기본 공격. skills.csv 의 knight_slash 와 같은 번호.
    static constexpr Common::SkillSpec kDefaultBasicAttack{
        .range = 5.0f, .cooldownMs = 600, .damage = 20, .id = Common::SkillId{1}, .maxTargets = 1};

    // 테이블 없이 세우는 테스트의 기본 수치
    static constexpr int32_t kDefaultMaxHp = 100;
    static constexpr float kDefaultMoveSpeed = 30.0f;

    Common::ECharacterClass classId{Common::ECharacterClass::Knight};
    int32_t maxHp{kDefaultMaxHp};
    // 0 = MP 를 쓰지 않는다
    int32_t maxMp{};
    int32_t hpRegen{};
    int32_t mpRegen{};
    float moveSpeed{kDefaultMoveSpeed};
    // 앞 basicSkillCount 개가 기본 공격 연타 단계(classes.csv basic_skills), 그 뒤가 퀵슬롯 기술(skills). 둘을 한 배열에 두는 까닭은
    // 서버가 받는 기술인가(FindSkill)를 한 번에 보려는 것뿐이다 -- 연타 순서는 강제하지 않는다(skills.csv 머리말).
    std::array<Common::SkillSpec, Common::kMaxClassBasicSkills + Common::kMaxClassSkills> skills{kDefaultBasicAttack};
    uint8_t skillCount{1};
    uint8_t basicSkillCount{1};

    [[nodiscard]] std::span<const Common::SkillSpec> Skills() const noexcept
    {
        return std::span(skills).first(skillCount);
    }

    [[nodiscard]] std::span<const Common::SkillSpec> BasicSkills() const noexcept
    {
        return std::span(skills).first(basicSkillCount);
    }

    [[nodiscard]] std::span<const Common::SkillSpec> QuickSkills() const noexcept
    {
        return Skills().subspan(basicSkillCount);
    }

    // 연타 첫 단계
    [[nodiscard]] const Common::SkillSpec& BasicAttack() const noexcept { return skills[0]; }

    [[nodiscard]] const Common::SkillSpec* FindSkill(const Common::SkillId id) const noexcept
    {
        const auto ownSkills = Skills();
        const auto found = std::ranges::find(ownSkills, id, &Common::SkillSpec::id);
        return found != ownSkills.end() ? &*found : nullptr;
    }
};
// 기본 직업 수치 상수를 두지 않는다: 플레이어는 늘 classes.csv 줄로 만든다(테스트는 Tests/TestClasses.h).
