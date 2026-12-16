#include "pch.h"
#include "Data/BotGameData.h"

#include "Server/Common/Src/ClassSkillList.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    // 표마다 받는 범위(ZoneServer 표 검사와 같은 값, BotServer 는 ZoneServer 를 include 하지 않아 따로 둔다).
    // zones.csv 격자 칸 번호(row·column)의 최댓값
    constexpr int32_t kMaxZoneGridIndex = 63;
    constexpr int32_t kMaxZoneId = 10000;
    constexpr int32_t kMaxClassHp = 1'000'000;
    constexpr float kMaxClassMoveSpeed = 1000.0f;
    constexpr float kMaxSkillRange = 1000.0f;
    constexpr int32_t kMaxSkillCooldownMs = 600'000;
    constexpr int32_t kMaxSkillMpCost = 10'000;
    constexpr int32_t kMaxSkillDamage = 1'000'000;
    constexpr int32_t kMaxSkillCastMs = 60'000;
    constexpr int32_t kMaxSkillHitMs = 60'000;
    constexpr float kMaxSkillAngleDeg = 360.0f;
    constexpr float kMaxProjectileSpeed = 10'000.0f;
    constexpr int32_t kMaxLevelHpPct = 10000;
    // levels.csv hp_pct 의 기준(100 = 직업 HP 그대로)
    constexpr int32_t kHundredPercent = 100;

    // 행 0 이 위쪽(y 가 큰 쪽)이다(zones.csv 머리말).
    [[nodiscard]] std::vector<BotGameData::ZoneBox> ReadZones(const Core::CsvFile& file)
    {
        int64_t rows = 0;
        for (const auto& row : file.Rows())
        {
            rows = std::max(rows, row.Int("row", 0, kMaxZoneGridIndex) + 1);
        }

        std::vector<BotGameData::ZoneBox> zones;
        for (const auto& row : file.Rows())
        {
            const auto size = row.Float("size", 1.0f, 10000.0f);
            const auto column = static_cast<float>(row.Int("column", 0, kMaxZoneGridIndex));
            const auto fromBottom = static_cast<float>(rows - 1 - row.Int("row", 0, kMaxZoneGridIndex));
            zones.push_back(BotGameData::ZoneBox{
                .zoneId = Common::ZoneId{static_cast<uint32_t>(row.Int("id", 1, kMaxZoneId))},
                .minX = column * size,
                .minY = fromBottom * size,
                .maxX = (column + 1) * size,
                .maxY = (fromBottom + 1) * size,
            });
        }
        return zones;
    }

    // basic_skills 다음 skills("1|8|9" + "10|11|..."). basicSkillCount = basic_skills 개수.
    void ReadClassSkills(const Core::CsvFile::Row& row, BotGameData::ClassInfo& info)
    {
        auto skills = Common::ParseClassSkillList(row.Text("basic_skills"));
        if (!skills || skills->empty())
        {
            throw std::runtime_error(std::format("{} 기술 번호가 비었거나 숫자가 아니다", row.Where("basic_skills")));
        }
        const auto quick = Common::ParseClassSkillList(row.Text("skills"));
        if (!quick)
        {
            throw std::runtime_error(std::format("{} 기술 번호가 숫자가 아니다", row.Where("skills")));
        }
        info.basicSkillCount = skills->size();
        skills->insert(skills->end(), quick->begin(), quick->end());
        info.skills = std::move(*skills);
    }

    template <typename TEnum, size_t N>
    [[nodiscard]] TEnum ReadEnum(const Core::CsvFile::Row& row, const std::string_view column,
                                 const std::array<Core::EnumName<TEnum>, N>& names)
    {
        if (const auto value = Core::FindEnum(names, row.Text(column)))
        {
            return *value;
        }
        throw std::runtime_error(std::format("{} 모르는 값 '{}'", row.Where(column), row.Text(column)));
    }

    // ...Or 셋: game-data.yml 의 default(열이 없을 때)·empty(칸이 비었을 때)와 같게 읽는다(Zone 생성 SkillTable::Load 와 같다).
    // BotServer 가 더 엄격하면 Zone 이 받는 표에서 BotServer 만 뜨지 않는다.
    template <typename TEnum, size_t N>
    [[nodiscard]] TEnum ReadEnumOr(const Core::CsvFile& file, const Core::CsvFile::Row& row,
                                   const std::string_view column, const std::array<Core::EnumName<TEnum>, N>& names,
                                   const TEnum fallback)
    {
        return !file.HasColumn(column) || row.Text(column).empty() ? fallback : ReadEnum(row, column, names);
    }

    [[nodiscard]] int64_t ReadIntOr(const Core::CsvFile& file, const Core::CsvFile::Row& row,
                                    const std::string_view column, const int64_t fallback, const int64_t minValue,
                                    const int64_t maxValue)
    {
        return file.HasColumn(column) ? row.Int(column, minValue, maxValue) : fallback;
    }

    [[nodiscard]] float ReadFloatOr(const Core::CsvFile& file, const Core::CsvFile::Row& row,
                                    const std::string_view column, const float fallback, const float minValue,
                                    const float maxValue)
    {
        return file.HasColumn(column) ? row.Float(column, minValue, maxValue) : fallback;
    }

    // hit_times_ms("250|730|1550", 1~kMaxSkillHits 개).
    void ReadHitTimes(const Core::CsvFile::Row& row, Common::SkillSpec& spec)
    {
        const auto text = row.Text("hit_times_ms");
        for (const auto part : std::views::split(text, '|'))
        {
            const std::string_view cell(part.begin(), part.end());
            int32_t value{};
            const auto [ptr, error] = std::from_chars(cell.data(), cell.data() + cell.size(), value);
            if (error != std::errc{} || ptr != cell.data() + cell.size() || value < 0 || value > kMaxSkillHitMs
                || spec.hitCount >= Common::kMaxSkillHits)
            {
                throw std::runtime_error(std::format("{} 타격 시각이 틀렸다: {}", row.Where("hit_times_ms"), text));
            }
            spec.hitTimesMs.at(spec.hitCount++) = value;
        }
    }

    [[nodiscard]] Common::SkillSpec ReadSkill(const Core::CsvFile& file, const Core::CsvFile::Row& row)
    {
        Common::SkillSpec spec{
            .range = row.Float("range", 0.0f, kMaxSkillRange),
            .cooldownMs = row.Int("cooldown_ms", 0, kMaxSkillCooldownMs),
            .damage = static_cast<int32_t>(row.Int("damage", 0, kMaxSkillDamage)),
            .id = Common::SkillId{static_cast<uint8_t>(row.Int("id", 1, std::numeric_limits<uint8_t>::max()))},
            .shape = ReadEnum(row, "shape", Common::kESkillShapeNames),
            .origin = ReadEnum(row, "origin", Common::kESkillOriginNames),
            .size = row.Float("size", 0.0f, kMaxSkillRange),
            .angleDeg = row.Float("angle", 0.0f, kMaxSkillAngleDeg),
            .width = row.Float("width", 0.0f, kMaxSkillRange),
            .castMs = row.Int("cast_ms", 0, kMaxSkillCastMs),
            .projectileSpeed = row.Float("projectile_speed", 0.0f, kMaxProjectileSpeed),
            .effect = ReadEnumOr(file, row, "effect", Common::kESkillEffectNames, Common::ESkillEffect::None),
            .mpCost = static_cast<int32_t>(ReadIntOr(file, row, "mp_cost", 0, 0, kMaxSkillMpCost)),
            .count = static_cast<uint8_t>(ReadIntOr(file, row, "count", 1, 1, std::numeric_limits<uint8_t>::max())),
            .casterMove = ReadEnumOr(file, row, "caster_move", Common::kESkillMoveNames, Common::ESkillMove::None),
            .moveDistance = ReadFloatOr(file, row, "move_distance", 0.0f, 0.0f, kMaxSkillRange),
        };
        ReadHitTimes(row, spec);
        return spec;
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

BotGameData BotGameData::Parse(const std::string_view zones, const std::string_view classes,
                               const std::string_view skills, const std::string_view monsters,
                               const std::string_view levels)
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
        ClassInfo info{.maxHp = static_cast<int32_t>(row.Int("hp", 1, kMaxClassHp)),
                       .moveSpeed = row.Float("move_speed", 1.0f, kMaxClassMoveSpeed)};
        ReadClassSkills(row, info);
        data._classes[static_cast<uint8_t>(row.Int("id", 1, std::numeric_limits<uint8_t>::max()))] = std::move(info);
    }
    for (const auto& row : skills.Rows())
    {
        const auto spec = ReadSkill(skills, row);
        data._skills[spec.id.Value()] = spec;
    }
    for (const auto& row : monsters.Rows())
    {
        if (row.Text("ai") == "dummy")
        {
            data._dummyMonsters.insert(static_cast<uint8_t>(row.Int("id", 1, std::numeric_limits<uint8_t>::max())));
        }
    }
    for (const auto& row : levels.Rows())
    {
        data._levelHpPcts[static_cast<uint8_t>(row.Int("level", 1, std::numeric_limits<uint8_t>::max()))] =
            static_cast<int32_t>(row.Int("hp_pct", 1, kMaxLevelHpPct));
    }
    return data;
}

int32_t BotGameData::MaxHpAt(const int32_t classHp, const uint8_t level) const
{
    const auto found = _levelHpPcts.find(level);
    const auto pct = found == _levelHpPcts.end() ? kHundredPercent : found->second;
    return std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(classHp) * pct / kHundredPercent));
}

const BotGameData::ZoneBox* BotGameData::FindZone(const Common::ZoneId zoneId) const
{
    const auto found = std::ranges::find(_zones, zoneId, &ZoneBox::zoneId);
    return found == _zones.end() ? nullptr : &*found;
}

BotGameData::ZoneBox BotGameData::WorldBox() const
{
    if (_zones.empty())
    {
        return {};
    }
    ZoneBox world{.minX = _zones.front().minX, .minY = _zones.front().minY, .maxX = _zones.front().maxX,
                  .maxY = _zones.front().maxY};
    for (const auto& zone : _zones)
    {
        world.minX = std::min(world.minX, zone.minX);
        world.minY = std::min(world.minY, zone.minY);
        world.maxX = std::max(world.maxX, zone.maxX);
        world.maxY = std::max(world.maxY, zone.maxY);
    }
    return world;
}

const BotGameData::ClassInfo* BotGameData::FindClass(const Common::ECharacterClass characterClass) const
{
    const auto found = _classes.find(static_cast<uint8_t>(characterClass));
    return found == _classes.end() ? nullptr : &found->second;
}

const Common::SkillSpec* BotGameData::FindSkill(const Common::SkillId skillId) const
{
    const auto found = _skills.find(skillId.Value());
    return found == _skills.end() ? nullptr : &found->second;
}
