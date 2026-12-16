#include "pch.h"
#include "Bot/ClassSkills.h"

#include "Server/Common/Src/ClassSkillList.h"
#include "Server/Core/Src/Base/CsvFile.h"

ClassSkills ClassSkills::Load(const std::string& dataDir)
{
    return Build(Core::CsvFile::Load((std::filesystem::path(dataDir) / "classes.csv").string()));
}

ClassSkills ClassSkills::Parse(const std::string_view classes)
{
    return Build(Core::CsvFile::Parse(classes, "classes.csv"));
}

ClassSkills ClassSkills::Build(const Core::CsvFile& classes)
{
    ClassSkills table;
    for (const auto& row : classes.Rows())
    {
        // 기본 공격 연타 단계와 퀵슬롯 기술 둘 다 Zone 이 받는 기술이다.
        auto basic = Common::ParseClassSkillList(row.Text("basic_skills"));
        if (!basic || basic->empty())
        {
            throw std::runtime_error(std::format("{} 기술 번호가 비었거나 숫자가 아니다", row.Where("basic_skills")));
        }
        const auto quick = Common::ParseClassSkillList(row.Text("skills"));
        if (!quick)
        {
            throw std::runtime_error(std::format("{} 기술 번호가 숫자가 아니다", row.Where("skills")));
        }
        basic->insert(basic->end(), quick->begin(), quick->end());
        table._skills[static_cast<uint8_t>(row.Int("id", 1, std::numeric_limits<uint8_t>::max()))] = std::move(*basic);
    }
    return table;
}

bool ClassSkills::Has(const Common::ECharacterClass characterClass, const Common::SkillId skill) const
{
    const auto found = _skills.find(static_cast<uint8_t>(characterClass));
    return found != _skills.end() && std::ranges::contains(found->second, skill);
}
