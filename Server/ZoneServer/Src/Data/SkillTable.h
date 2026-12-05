#pragma once

#include "Server/Common/Src/Combat.h"

namespace Core
{
    class CsvFile;
}

// 기술 테이블 Data/skills.csv. 서버와 클라이언트·StressBot(SkillTable.cs)이 **같은 파일**을 읽는다.
//
//   기술마다 한 줄: id(1~254, 와이어의 기술 번호), shape·origin(모양), range·size·angle·width(크기), cast_ms(시전),
//   cooldown_ms·damage, projectile_speed(투사체), max_targets, effect·duration_ms(자기 효과 기술 self 만, 열이 없으면 none·0)
//
// Load : 줄마다 형식·범위, id 겹침, 모양마다 맞는 열 조합(Validate). 다른 표를 보지 않으므로 PostLoad 가 없다 --
//        직업(classes.csv skills)·보스(monsters.csv area_skill)가 이 표를 보는 쪽이다(각자의 PostLoad).
//
// 서버가 안 쓰는 열(key·name)은 읽지 않는다. 틀린 값은 파일:줄과 함께 던진다.
class SkillTable final
{
public:
    void Load(const Core::CsvFile& file);

    [[nodiscard]] const Common::SkillSpec* Find(const Common::SkillId id) const noexcept;
    [[nodiscard]] std::span<const Common::SkillSpec> All() const noexcept { return _skills; }

    // 모양마다 맞는 열 조합인가. 틀리면 이유(어느 열이 왜), 맞으면 빈 문자열. 테스트가 직접 본다.
    [[nodiscard]] static std::string Validate(const Common::SkillSpec& spec);

private:
    std::vector<Common::SkillSpec> _skills;   // id 순서
};
