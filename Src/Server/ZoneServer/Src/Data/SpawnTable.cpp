#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

void SpawnTable::OnLoaded(const Core::CsvFile&)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        if (row.x)
        {
            // 한 마리면 원 위에 설 것이 없다: 적어 두면 조용히 무시하지 않고 막는다. 0 도 비워 둔다.
            if (row.radius && row.count == 1)
            {
                Fail(std::format("{} radius 는 여러 마리(count 2 이상)일 때만 쓴다(한 마리는 그 자리에 선다, 비워 둔다)", Where(at, "radius")));
            }
            if (row.count > 1 && row.radius.value_or(0.0f) <= 0.0f)
            {
                Fail(std::format("{} 자리(x·y)에 여러 마리(count {})를 세우려면 radius 가 있어야 한다(그 둘레 원 위에 선다)",
                                 Where(at, "count"), row.count));
            }
        }
        else if (row.radius || row.respawnMs || row.corpseMs)
        {
            Fail(std::format("{} radius·respawn_ms·corpse_ms 는 자리(x·y)를 적은 줄만 쓴다",
                             Where(at, row.radius ? "radius" : row.respawnMs ? "respawn_ms" : "corpse_ms")));
        }
    }
}

ZoneSpawnList BuildZoneSpawnList(const GameData& data, const std::span<const SpawnRow> rows,
                                 const Common::ZoneId zoneId, const int32_t scale,
                                 const std::function<std::string(size_t)>& where)
{
    const auto* const zone = data.Get<ZoneDef>(zoneId);
    const auto* const zoneRow = data.Get<ZoneRow>(zoneId);
    const auto width = zone->xMax - zone->xMin;
    const auto height = zone->yMax - zone->yMin;

    ZoneSpawnList list{.zoneId = zoneId};
    // 격자 배치할 (행 주소, 남은 수)
    std::vector<std::pair<const MonsterSpec*, int32_t>> gridEntries;
    for (const auto [index, row] : std::views::enumerate(rows))
    {
        if (row.zone != zoneId)
        {
            continue;
        }
        const auto at = where(static_cast<size_t>(index));
        const auto* const spec = data.Get<MonsterSpec>(row.monster);

        // 한 점 자리(x·y 줄의 count 1)는 그 자리에 한 마리라 배수를 곱하지 않는다.
        const int32_t count = row.x && row.count == 1 ? 1 : row.count * scale;
        if (row.x)
        {
            // 함정: 오른쪽·위쪽 끝은 존에 들지 않는다(ZoneDef::Contains).
            const Common::Position offset{*row.x, *row.y};
            const auto radius = row.radius.value_or(0.0f);
            const std::optional<std::chrono::milliseconds> respawn =
                row.respawnMs ? std::optional{std::chrono::milliseconds{*row.respawnMs}} : std::nullopt;
            const std::optional<std::chrono::milliseconds> corpse =
                row.corpseMs ? std::optional{std::chrono::milliseconds{*row.corpseMs}} : std::nullopt;
            for (const auto ring : std::views::iota(0, count))
            {
                const float angle = 2.0f * std::numbers::pi_v<float>
                    * static_cast<float>(ring) / static_cast<float>(count);
                const Common::Position spot = count == 1
                    ? offset
                    : Common::Position{offset.x + radius * std::cos(angle), offset.y + radius * std::sin(angle)};
                if (spot.x < 0.0f || spot.x >= width)
                {
                    Fail(std::format("{} x 존 {} 가로({}) 밖이다(x {}, radius {})", at, row.zone.Value(), width,
                                     offset.x, radius));
                }
                if (spot.y < 0.0f || spot.y >= height)
                {
                    Fail(std::format("{} y 존 {} 세로({}) 밖이다(y {}, radius {})", at, row.zone.Value(), height,
                                     offset.y, radius));
                }
                list.fixedSpawns.push_back(ZoneSpawnList::Fixed{spec, spot, respawn, corpse});
            }
        }
        else
        {
            gridEntries.emplace_back(spec, count);
        }

        // 배수가 1 보다 크면(데모·부하) 상한을 보지 않는다. 경고는 부르는 쪽(ZoneApp)이 남긴다.
        const auto total = std::ranges::fold_left(gridEntries | std::views::values, int64_t{0}, std::plus{})
            + static_cast<int64_t>(list.fixedSpawns.size());
        if (scale == 1 && total > zoneRow->maxMonsters)
        {
            Fail(std::format("{} count 존 {} 의 몬스터가 {} 를 넘는다", at, row.zone.Value(), zoneRow->maxMonsters));
        }
    }

    // 한 마리씩 돌아가며 꺼낸다: 한 종류가 한쪽에 몰리지 않게.
    auto& orderedSpecs = list.monsters;
    for (bool hasRemaining = true; hasRemaining;)
    {
        hasRemaining = false;
        for (auto& [spec, count] : gridEntries)
        {
            if (count > 0)
            {
                orderedSpecs.push_back(spec);
                --count;
                hasRemaining = true;
            }
        }
    }
    return list;
}

// 전제: ref 검사 뒤라 존·몬스터는 있다.
void SpawnTable::PostLoad(const GameData& data)
{
    std::vector<Common::ZoneId> zoneIds;
    for (const auto& row : _rows)
    {
        if (!std::ranges::contains(zoneIds, row.zone))
        {
            zoneIds.push_back(row.zone);
        }
    }

    const auto where = [this](const size_t index) { return std::format("{}:{}", _fileName, _lines[index]); };
    _specs.reserve(zoneIds.size());
    for (const auto zoneId : zoneIds)
    {
        _specs.push_back(BuildZoneSpawnList(data, _rows, zoneId, 1, where));
    }
}
