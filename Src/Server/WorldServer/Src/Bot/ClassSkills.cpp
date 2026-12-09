#include "pch.h"
#include "Bot/ClassSkills.h"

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
        auto& skills = table._skills[static_cast<uint8_t>(row.Int("id", 1, 255))];
        for (const auto part : std::views::split(row.Text("skills"), '|'))
        {
            const std::string_view text(part.begin(), part.end());
            uint8_t value{};
            const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || ptr != text.data() + text.size() || value == 0)
            {
                throw std::runtime_error(std::format("{} 기술 번호가 숫자가 아니다", row.Where("skills")));
            }
            skills.push_back(value);
        }
    }
    return table;
}

bool ClassSkills::Has(const Common::ECharacterClass characterClass, const Common::SkillId skill) const
{
    const auto found = _skills.find(static_cast<uint8_t>(characterClass));
    return found != _skills.end() && std::ranges::contains(found->second, skill.Value());
}
