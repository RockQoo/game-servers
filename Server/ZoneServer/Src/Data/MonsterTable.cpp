#include "pch.h"
#include "Data/MonsterTable.h"

#include "Data/ZoneTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[nodiscard]] EItemType ParseItem(const Core::CsvFile::Row& row)
    {
        const auto text = row.Text("drop_item");
        if (text.empty() || text == "None") { return EItemType::None; }
        if (text == "Feather") { return EItemType::Feather; }
        if (text == "Fur") { return EItemType::Fur; }
        if (text == "Claw") { return EItemType::Claw; }
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                  std::format("{} 모르는 아이템: '{}'(None·Feather·Fur·Claw)", row.Where("drop_item"), text));
    }

    // ai 열. 없는 표(테스트·옛 파일)는 전부 melee 다.
    [[nodiscard]] EMonsterAi ParseAi(const Core::CsvFile& file, const Core::CsvFile::Row& row)
    {
        if (!file.HasColumn("ai"))
        {
            return EMonsterAi::Melee;
        }
        constexpr std::array<std::pair<std::string_view, EMonsterAi>, 6> kNames{{
            {"melee", EMonsterAi::Melee}, {"ranged", EMonsterAi::Ranged}, {"coward", EMonsterAi::Coward},
            {"pack", EMonsterAi::Pack}, {"patrol", EMonsterAi::Patrol}, {"boss", EMonsterAi::Boss},
        }};
        const auto text = row.Text("ai");
        const auto found = std::ranges::find(kNames, text, &std::pair<std::string_view, EMonsterAi>::first);
        if (found == kNames.end())
        {
            throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument,
                                      std::format("{} 모르는 ai: '{}'(melee·ranged·coward·pack·patrol·boss)", row.Where("ai"), text));
        }
        return found->second;
    }

    [[noreturn]] void Fail(const std::string& message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, message);
    }
}

MonsterTable MonsterTable::Load(const std::string& monstersPath, const std::string& spawnsPath, const ZoneTable& zones)
{
    return Build(Core::CsvFile::Load(monstersPath), Core::CsvFile::Load(spawnsPath), zones);
}

MonsterTable MonsterTable::Parse(const std::string_view monstersCsv, const std::string_view spawnsCsv, const ZoneTable& zones)
{
    return Build(Core::CsvFile::Parse(monstersCsv, "monsters.csv"), Core::CsvFile::Parse(spawnsCsv, "spawns.csv"), zones);
}

MonsterTable MonsterTable::Build(const Core::CsvFile& monsters, const Core::CsvFile& spawns, const ZoneTable& zones)
{
    MonsterTable table;

    table._monsters.reserve(monsters.Rows().size());
    for (const auto& row : monsters.Rows())
    {
        const MonsterSpec spec{
            .templateId = static_cast<Common::MonsterTemplateId>(row.Int("id", 1, 255)),
            .maxHp = static_cast<int32_t>(row.Int("hp", 1, 100'000)),
            .aggroRadius = row.Float("aggro", 0.0f, 100.0f),
            .leashRadius = row.Float("leash", 1.0f, 500.0f),
            .speed = row.Float("speed", 0.1f, 100.0f),
            .bite = Common::SkillSpec{row.Float("range", 0.5f, 100.0f), row.Int("cooldown_ms", 50, 60'000),
                                      static_cast<int32_t>(row.Int("damage", 0, 100'000))},
            .dropGold = static_cast<int32_t>(row.Int("gold", 0, 1'000'000)),
            .dropItem = ParseItem(row),
            .ai = ParseAi(monsters, row),
        };
        if (table.Find(spec.templateId))
        {
            Fail(std::format("{} id {} 가 겹친다", row.Where("id"), spec.templateId));
        }
        table._monsters.push_back(spec);
    }
    std::ranges::sort(table._monsters, {}, &MonsterSpec::templateId);

    // 행 주소는 여기서부터 바뀌지 않는다(위에서 다 넣었다).
    for (const auto& row : spawns.Rows())
    {
        const auto zoneId = Common::ZoneId{static_cast<uint32_t>(row.Int("zone", 1, 10'000))};
        if (!zones.Find(zoneId))
        {
            Fail(std::format("{} zones.csv 에 없는 존 {}", row.Where("zone"), zoneId.Value()));
        }
        const auto id = static_cast<Common::MonsterTemplateId>(row.Int("monster", 1, 255));
        const auto* const spec = table.Find(id);
        if (!spec)
        {
            Fail(std::format("{} monsters.csv 에 없는 id {}", row.Where("monster"), id));
        }
        const auto count = row.Int("count", 1, kMaxPerZone);
        int64_t zoneTotal = count;
        for (const auto& earlier : table._spawns)
        {
            zoneTotal += earlier.zoneId == zoneId ? earlier.count : 0;
        }
        if (zoneTotal > kMaxPerZone)
        {
            Fail(std::format("{} 존 {} 의 몬스터가 {} 를 넘는다", row.Where("count"), zoneId.Value(), kMaxPerZone));
        }
        table._spawns.push_back(SpawnRow{zoneId, spec, static_cast<int32_t>(count)});
    }
    return table;
}

const MonsterSpec* MonsterTable::Find(const Common::MonsterTemplateId id) const noexcept
{
    const auto found = std::ranges::find(_monsters, id, &MonsterSpec::templateId);
    return found != _monsters.end() ? &*found : nullptr;
}

std::vector<const MonsterSpec*> MonsterTable::SpawnListFor(const Common::ZoneId zoneId) const
{
    // 그 존의 줄마다 남은 수를 들고 한 마리씩 돌아가며 꺼낸다.
    std::vector<std::pair<const MonsterSpec*, int32_t>> left;
    for (const auto& row : _spawns)
    {
        if (row.zoneId == zoneId)
        {
            left.emplace_back(row.spec, row.count);
        }
    }

    std::vector<const MonsterSpec*> order;
    for (bool any = true; any;)
    {
        any = false;
        for (auto& [spec, count] : left)
        {
            if (count > 0)
            {
                order.push_back(spec);
                --count;
                any = true;
            }
        }
    }
    return order;
}
