#pragma once

#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/Ids.h"

namespace Core
{
    class CsvFile;
}

// 직업마다 쓸 수 있는 기술(classes.csv 의 basic_skills·skills 열). World 는 다른 수치는 읽지 않고 이것만 읽는다:
// 오프라인 시작 요청의 기술을 여기서 거르지 않으면 봇이 Zone 에서 UnknownSkill 로 계속 거절당하며 서 있다.
class ClassSkills final
{
public:
    // dataDir/classes.csv. 틀리면 파일:줄과 함께 던진다.
    [[nodiscard]] static ClassSkills Load(const std::string& dataDir);

    // 테스트: 문자열 표에서 읽는다.
    [[nodiscard]] static ClassSkills Parse(std::string_view classes);

    [[nodiscard]] bool Has(Common::ECharacterClass characterClass, Common::SkillId skill) const;

private:
    [[nodiscard]] static ClassSkills Build(const Core::CsvFile& classes);

    std::unordered_map<uint8_t, std::vector<Common::SkillId>> _skills;
};
