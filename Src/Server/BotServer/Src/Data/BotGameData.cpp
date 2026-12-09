#include "pch.h"
#include "Data/BotGameData.h"

#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    // 행 0 이 위쪽(y 가 큰 쪽)이다(zones.csv 머리말).
    [[nodiscard]] std::vector<BotGameData::ZoneBox> ReadZones(const Core::CsvFile& file)
    {
        int64_t rows = 0;
        for (const auto& row : file.Rows())
        {
            rows = std::max(rows, row.Int("row", 0, 63) + 1);
        }

        std::vector<BotGameData::ZoneBox> zones;
        for (const auto& row : file.Rows())
        {
            const auto size = row.Float("size", 1.0f, 10000.0f);
            const auto column = static_cast<float>(row.Int("column", 0, 63));
            const auto fromBottom = static_cast<float>(rows - 1 - row.Int("row", 0, 63));
            zones.push_back(BotGameData::ZoneBox{
                .zoneId = Common::ZoneId{static_cast<uint32_t>(row.Int("id", 1, 10000))},
                .minX = column * size,
                .minY = fromBottom * size,
                .maxX = (column + 1) * size,
                .maxY = (fromBottom + 1) * size,
            });
        }
        return zones;
    }

    // "1|2|3|7". 첫 칸 = 기본 공격(classes.csv 머리말: 첫 칸이 1번 키).
    [[nodiscard]] std::vector<Common::SkillId> Skills(const Core::CsvFile::Row& row)
    {
        std::vector<Common::SkillId> skills;
        for (const auto part : std::views::split(row.Text("skills"), '|'))
        {
            const std::string_view text(part.begin(), part.end());
            uint8_t value{};
            const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || ptr != text.data() + text.size() || value == 0)
            {
                throw std::runtime_error(std::format("{} 기술 번호가 숫자가 아니다", row.Where("skills")));
            }
            skills.push_back(Common::SkillId{value});
        }
        return skills;
    }
}

BotGameData BotGameData::Load(const std::string& dataDir)
{
    const auto read = [&dataDir](const std::string_view name)
    {
        return Core::CsvFile::Load((std::filesystem::path(dataDir) / name).string());
    };
    return Build(read("zones.csv"), read("classes.csv"), read("skills.csv"), read("monsters.csv"), read("levels.csv"));
}

BotGameData BotGameData::Parse(const std::string_view zones, const std::string_view classes, const std::string_view skills,
                               const std::string_view monsters, const std::string_view levels)
{
    return Build(Core::CsvFile::Parse(zones, "zones.csv"), Core::CsvFile::Parse(classes, "classes.csv"),
                 Core::CsvFile::Parse(skills, "skills.csv"), Core::CsvFile::Parse(monsters, "monsters.csv"),
                 Core::CsvFile::Parse(levels, "levels.csv"));
}

BotGameData BotGameData::Build(const Core::CsvFile& zones, const Core::CsvFile& classes, const Core::CsvFile& skills,
                               const Core::CsvFile& monsters, const Core::CsvFile& levels)
{
    BotGameData data;
    data._zones = ReadZones(zones);
    for (const auto& row : classes.Rows())
    {
        auto classSkills = Skills(row);
        const auto basicSkill = classSkills.front();
        data._classes[static_cast<uint8_t>(row.Int("id", 1, 255))] =
            ClassInfo{static_cast<int32_t>(row.Int("hp", 1, 1'000'000)), row.Float("move_speed", 1.0f, 1000.0f), basicSkill,
                      std::move(classSkills)};
    }
    for (const auto& row : skills.Rows())
    {
        data._skills[static_cast<uint8_t>(row.Int("id", 1, 255))] =
            SkillInfo{row.Float("range", 0.0f, 1000.0f), std::chrono::milliseconds{row.Int("cooldown_ms", 0, 600'000)}};
    }
    for (const auto& row : monsters.Rows())
    {
        if (row.Text("ai") == "dummy")
        {
            data._dummyMonsters.insert(static_cast<uint8_t>(row.Int("id", 1, 255)));
        }
    }
    for (const auto& row : levels.Rows())
    {
        data._levelHpPct[static_cast<uint8_t>(row.Int("level", 1, 255))] = static_cast<int32_t>(row.Int("hp_pct", 1, 10000));
    }
    return data;
}

int32_t BotGameData::MaxHpAt(const int32_t classHp, const uint8_t level) const
{
    const auto found = _levelHpPct.find(level);
    const auto pct = found == _levelHpPct.end() ? 100 : found->second;
    return std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(classHp) * pct / 100));
}

const BotGameData::ZoneBox* BotGameData::FindZone(const Common::ZoneId zoneId) const
{
    const auto found = std::ranges::find(_zones, zoneId, &ZoneBox::zoneId);
    return found == _zones.end() ? nullptr : &*found;
}

const BotGameData::ClassInfo* BotGameData::FindClass(const Common::ECharacterClass characterClass) const
{
    const auto found = _classes.find(static_cast<uint8_t>(characterClass));
    return found == _classes.end() ? nullptr : &found->second;
}

const BotGameData::SkillInfo* BotGameData::FindSkill(const Common::SkillId skillId) const
{
    const auto found = _skills.find(skillId.Value());
    return found == _skills.end() ? nullptr : &found->second;
}
