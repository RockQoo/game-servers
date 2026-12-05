#include "pch.h"
#include "Data/SpawnTable.h"

#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(const std::string& message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, message);
    }
}

void SpawnTable::Load(const Core::CsvFile& file)
{
    _rows.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        _rows.push_back(Row{
            .zoneId = Common::ZoneId{static_cast<uint32_t>(line.Int("zone", 1, 10'000))},
            .monsterId = static_cast<Common::MonsterTemplateId>(line.Int("monster", 1, 255)),
            .count = static_cast<int32_t>(line.Int("count", 1, kMaxPerZone)),
            .where = std::format("{}:{}", file.Name(), line.Line()),
        });
    }
}

void SpawnTable::PostLoad(const GameData& data)
{
    // 줄마다 행 주소와 남은 수. 존 순서는 처음 나온 순서 그대로다.
    std::vector<std::pair<Common::ZoneId, std::vector<std::pair<const MonsterSpec*, int32_t>>>> zones;
    for (const auto& row : _rows)
    {
        if (!data.Get<ZoneDef>(row.zoneId))
        {
            Fail(std::format("{} zone zones.csv 에 없는 존 {}", row.where, row.zoneId.Value()));
        }
        const auto* const spec = data.Get<MonsterSpec>(row.monsterId);
        if (!spec)
        {
            Fail(std::format("{} monster monsters.csv 에 없는 id {}", row.where, row.monsterId));
        }

        auto found = std::ranges::find(zones, row.zoneId, &decltype(zones)::value_type::first);
        if (found == zones.end())
        {
            found = zones.insert(zones.end(), {row.zoneId, {}});
        }
        found->second.emplace_back(spec, row.count);

        const auto total = std::ranges::fold_left(found->second | std::views::values, int64_t{0}, std::plus{});
        if (total > kMaxPerZone)
        {
            Fail(std::format("{} count 존 {} 의 몬스터가 {} 를 넘는다", row.where, row.zoneId.Value(), kMaxPerZone));
        }
    }

    // 존마다 한 마리씩 돌아가며 꺼내 세울 순서를 만든다.
    _lists.reserve(zones.size());
    for (auto& [zoneId, left] : zones)
    {
        auto& order = _lists.emplace_back(ZoneSpawnList{.zoneId = zoneId}).monsters;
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
    }
}

const ZoneSpawnList* SpawnTable::Find(const Common::ZoneId zoneId) const noexcept
{
    const auto found = std::ranges::find(_lists, zoneId, &ZoneSpawnList::zoneId);
    return found != _lists.end() ? &*found : nullptr;
}
