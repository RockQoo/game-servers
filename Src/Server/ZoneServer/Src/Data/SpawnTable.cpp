#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

// spawns.csv 의 사람 코드(서버만 읽는다). 형식·범위, x·y 를 같이 두기(with), zone·monster 가 다른 표에 있나(ref)는 생성된 코드다.

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

// 표 안: radius·respawn_ms 는 x·y 줄만, x·y 줄의 count 가 2 이상이면 radius 필수, count 1 이면 radius 금지.
void SpawnTable::OnLoaded(const Core::CsvFile&)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        if (row.x)
        {
            // 한 마리면 원 위에 고르게 설 것이 없다 -- 적어 두면 조용히 무시하지 않고 막는다(리뷰 C1-06). 0 도 비워 둔다.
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
        else if (row.radius || row.respawnMs)
        {
            Fail(std::format("{} radius·respawn_ms 는 자리(x·y)를 적은 줄만 쓴다", Where(at, row.radius ? "radius" : "respawn_ms")));
        }
    }
}

// 존 하나: 정해진 자리가 존 안인가, (배수 1이면) 존 하나 합계가 zones.csv max_monsters 이하인가.
// 2차 가공: 몬스터 id 를 MonsterTable 행 주소로 잇고, 세울 순서(ZoneSpawnList)를 만든다.
ZoneSpawnList BuildZoneSpawnList(const GameData& data, const std::span<const SpawnRow> rows, const Common::ZoneId zoneId,
                                 const int32_t scale, const std::function<std::string(size_t)>& where)
{
    const auto* const zone = data.Get<ZoneDef>(zoneId);
    const auto* const zoneRow = data.Get<ZoneRow>(zoneId);
    const auto width = zone->xMax - zone->xMin;
    const auto height = zone->yMax - zone->yMin;

    ZoneSpawnList list{.zoneId = zoneId};
    std::vector<std::pair<const MonsterSpec*, int32_t>> grid;   // 격자 배치할 (행 주소, 남은 수)
    for (const auto [index, row] : std::views::enumerate(rows))
    {
        if (row.zone != zoneId)
        {
            continue;
        }
        // "spawns.csv:3" -- 오류 문구의 줄 위치(열 이름은 문구 안에 따로 적는다).
        const auto at = where(static_cast<size_t>(index));
        const auto* const spec = data.Get<MonsterSpec>(row.monster);

        // 배수는 마리 수에 곱한다. 한 점 자리(x·y 줄의 count 1)는 그 자리에 한 마리라 곱하지 않는다.
        const int32_t count = row.x && row.count == 1 ? 1 : row.count * scale;
        if (row.x)
        {
            // 한 마리면 그 점, 여러 마리면 그 점 둘레 원 위에 고르게(몰이 스폰). 오른쪽·위쪽 끝은 존에 들지 않는다(ZoneDef::Contains).
            const Common::Position offset{*row.x, *row.y};
            const auto radius = row.radius.value_or(0.0f);
            const std::optional<std::chrono::milliseconds> respawn =
                row.respawnMs ? std::optional{std::chrono::milliseconds{*row.respawnMs}} : std::nullopt;
            for (const auto ring : std::views::iota(0, count))
            {
                const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(ring) / static_cast<float>(count);
                const Common::Position spot = count == 1
                    ? offset
                    : Common::Position{offset.x + radius * std::cos(angle), offset.y + radius * std::sin(angle)};
                if (spot.x < 0.0f || spot.x >= width)
                {
                    Fail(std::format("{} x 존 {} 가로({}) 밖이다(x {}, radius {})", at, row.zone.Value(), width, offset.x, radius));
                }
                if (spot.y < 0.0f || spot.y >= height)
                {
                    Fail(std::format("{} y 존 {} 세로({}) 밖이다(y {}, radius {})", at, row.zone.Value(), height, offset.y, radius));
                }
                list.fixed.push_back(ZoneSpawnList::Fixed{spec, spot, respawn});
            }
        }
        else
        {
            grid.emplace_back(spec, count);
        }

        // 배수가 1 보다 크면(데모·부하) 상한을 보지 않는다 -- 부르는 쪽(ZoneApp)이 경고를 남긴다.
        const auto total = std::ranges::fold_left(grid | std::views::values, int64_t{0}, std::plus{})
            + static_cast<int64_t>(list.fixed.size());
        if (scale == 1 && total > zoneRow->maxMonsters)
        {
            Fail(std::format("{} count 존 {} 의 몬스터가 {} 를 넘는다", at, row.zone.Value(), zoneRow->maxMonsters));
        }
    }

    // 한 마리씩 돌아가며 꺼내 세울 순서를 만든다.
    auto& order = list.monsters;
    for (bool any = true; any;)
    {
        any = false;
        for (auto& [spec, count] : grid)
        {
            if (count > 0)
            {
                order.push_back(spec);
                --count;
                any = true;
            }
        }
    }
    return list;
}

// 표 사이(ref 검사 뒤라 존·몬스터는 있다): 존마다 BuildZoneSpawnList(배수 1). 존 순서는 처음 나온 순서다.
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
