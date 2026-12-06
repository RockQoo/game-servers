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
    const bool hasPosition = file.HasColumn("x") && file.HasColumn("y");
    if (file.HasColumn("x") != file.HasColumn("y"))
    {
        Fail(std::format("{} 자리 열은 x·y 를 같이 둔다(하나만 있다)", file.Name()));
    }
    _rows.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        Row row{
            .zoneId = Common::ZoneId{static_cast<uint32_t>(line.Int("zone", 1, 10'000))},
            .monsterId = static_cast<Common::MonsterTemplateId>(line.Int("monster", 1, 255)),
            .count = static_cast<int32_t>(line.Int("count", 1, kMaxPerZone)),
            .where = std::format("{}:{}", file.Name(), line.Line()),
        };
        // x·y 는 둘 다 적거나 둘 다 비운다. 존 크기 안인지는 PostLoad 가 존 표를 보고 확인한다.
        const auto optionalText = [&](const std::string_view column) { return file.HasColumn(column) ? line.Text(column) : std::string_view{}; };
        if (hasPosition && (!line.Text("x").empty() || !line.Text("y").empty()))
        {
            row.offset = Common::Position{line.Float("x", 0.0f, 100'000.0f), line.Float("y", 0.0f, 100'000.0f)};
            if (!optionalText("radius").empty())
            {
                // 한 마리면 원 위에 고르게 설 것이 없다 -- 적어 두면 조용히 무시하지 않고 막는다(리뷰 C1-06). 0 도 비워 둔다.
                if (row.count == 1)
                {
                    Fail(std::format("{} radius 는 여러 마리(count 2 이상)일 때만 쓴다(한 마리는 그 자리에 선다, 비워 둔다)", line.Where("radius")));
                }
                row.radius = line.Float("radius", 0.0f, 100.0f);
            }
            if (row.count > 1 && row.radius <= 0.0f)
            {
                Fail(std::format("{} 자리(x·y)에 여러 마리(count {})를 세우려면 radius 가 있어야 한다(그 둘레 원 위에 선다)",
                                 line.Where("count"), row.count));
            }
            if (!optionalText("respawn_ms").empty())
            {
                row.respawn = std::chrono::milliseconds{line.Int("respawn_ms", 0, 600'000)};
            }
        }
        else if (!optionalText("radius").empty() || !optionalText("respawn_ms").empty())
        {
            Fail(std::format("{} radius·respawn_ms 는 자리(x·y)를 적은 줄만 쓴다", line.Where(optionalText("radius").empty() ? "respawn_ms" : "radius")));
        }
        _rows.push_back(std::move(row));
    }
}

void SpawnTable::PostLoad(const GameData& data)
{
    // 줄마다 행 주소와 남은 수. 존 순서는 처음 나온 순서 그대로다.
    // 존마다 격자 배치할 (행 주소, 남은 수)와 정해진 자리. 존 순서는 처음 나온 순서 그대로다.
    struct ZoneRows
    {
        Common::ZoneId zoneId{};
        std::vector<std::pair<const MonsterSpec*, int32_t>> grid;
        std::vector<ZoneSpawnList::Fixed> fixed;
    };
    std::vector<ZoneRows> zones;
    for (const auto& row : _rows)
    {
        const auto* const zone = data.Get<ZoneDef>(row.zoneId);
        if (!zone)
        {
            Fail(std::format("{} zone zones.csv 에 없는 존 {}", row.where, row.zoneId.Value()));
        }
        const auto* const spec = data.Get<MonsterSpec>(row.monsterId);
        if (!spec)
        {
            Fail(std::format("{} monster monsters.csv 에 없는 id {}", row.where, row.monsterId));
        }

        auto found = std::ranges::find(zones, row.zoneId, &ZoneRows::zoneId);
        if (found == zones.end())
        {
            found = zones.insert(zones.end(), ZoneRows{.zoneId = row.zoneId});
        }
        if (row.offset)
        {
            // 한 마리면 그 점, 여러 마리면 그 점 둘레 원 위에 고르게(몰이 스폰). 오른쪽·위쪽 끝은 존에 들지 않는다(ZoneDef::Contains).
            const auto width = zone->xMax - zone->xMin;
            const auto height = zone->yMax - zone->yMin;
            for (const auto index : std::views::iota(0, row.count))
            {
                const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(index) / static_cast<float>(row.count);
                const Common::Position at = row.count == 1
                    ? *row.offset
                    : Common::Position{row.offset->x + row.radius * std::cos(angle), row.offset->y + row.radius * std::sin(angle)};
                if (at.x < 0.0f || at.x >= width)
                {
                    Fail(std::format("{} x 존 {} 가로({}) 밖이다(x {}, radius {})", row.where, row.zoneId.Value(), width, row.offset->x, row.radius));
                }
                if (at.y < 0.0f || at.y >= height)
                {
                    Fail(std::format("{} y 존 {} 세로({}) 밖이다(y {}, radius {})", row.where, row.zoneId.Value(), height, row.offset->y, row.radius));
                }
                found->fixed.push_back(ZoneSpawnList::Fixed{spec, at, row.respawn});
            }
        }
        else
        {
            found->grid.emplace_back(spec, row.count);
        }

        const auto total = std::ranges::fold_left(found->grid | std::views::values, int64_t{0}, std::plus{})
            + static_cast<int64_t>(found->fixed.size());
        if (total > kMaxPerZone)
        {
            Fail(std::format("{} count 존 {} 의 몬스터가 {} 를 넘는다", row.where, row.zoneId.Value(), kMaxPerZone));
        }
    }

    // 존마다 한 마리씩 돌아가며 꺼내 세울 순서를 만든다.
    _lists.reserve(zones.size());
    for (auto& [zoneId, left, fixed] : zones)
    {
        auto& list = _lists.emplace_back(ZoneSpawnList{.zoneId = zoneId, .fixed = std::move(fixed)});
        auto& order = list.monsters;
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
