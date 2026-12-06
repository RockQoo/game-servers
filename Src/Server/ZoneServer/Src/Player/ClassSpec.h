#pragma once

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/Combat.h"

// 직업 하나의 수치(Shared/Data/classes.csv 한 줄 + 그 줄이 고른 skills.csv 기술들). Player 가 만들 때 값으로 받아 끝까지 들고 있는다
// (Monster 의 MonsterSpec 과 같은 모양).
//
//   최대 HP     CombatComponent 의 maxHp
//   이동 속도   서버는 아직 걸음 상한으로 보지 않는다(zone.cfg move.max_step, MoveComponent). 클라이언트·봇이 같은 csv 에서 읽어 걷는다
//   기술        classes.csv 의 skills 열이 고른 skills.csv 줄(1~4개, 첫 번째가 기본 공격). ClassTable::PostLoad 가 수치를 채운다.
//               목록에 없는 기술 요청은 UnknownSkill 로 거절한다(CombatComponent::HandleAttack)
struct ClassSpec
{
    using Key = Common::ECharacterClass;   // GetGameData().Get<ClassSpec>(class)

    // 테이블 없이 세우는 테스트의 기본 공격(직업 도입 전 근거리 수치). skills.csv 의 knight_slash 와 같은 번호.
    static constexpr Common::SkillSpec kDefaultBasicAttack{
        .range = 5.0f, .cooldownMs = 600, .damage = 20, .id = Common::SkillId{1}, .maxTargets = 1};

    Common::ECharacterClass classId{Common::ECharacterClass::Knight};
    int32_t maxHp{100};
    float moveSpeed{30.0f};
    std::array<Common::SkillSpec, Common::kMaxClassSkills> skills{kDefaultBasicAttack};
    uint8_t skillCount{1};

    [[nodiscard]] std::span<const Common::SkillSpec> Skills() const noexcept { return std::span(skills).first(skillCount); }

    [[nodiscard]] const Common::SkillSpec& BasicAttack() const noexcept { return skills[0]; }

    // 이 직업의 기술이면 그 수치, 아니면 nullptr.
    [[nodiscard]] const Common::SkillSpec* FindSkill(const Common::SkillId id) const noexcept
    {
        const auto mine = Skills();
        const auto found = std::ranges::find(mine, id, &Common::SkillSpec::id);
        return found != mine.end() ? &*found : nullptr;
    }
};
// 코드 안에 기본 직업 수치 상수를 두지 않는다 -- 플레이어는 늘 classes.csv 줄로 만든다(Player 생성자에 기본 인자가 없다).
// 테이블 없이 세우는 테스트의 수치는 Tests/TestClasses.h 의 TestSupport::kTestClassSpec.
