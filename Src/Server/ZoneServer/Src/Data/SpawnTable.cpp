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

// 표 사이(ref 검사 뒤라 존·몬스터는 있다): 정해진 자리가 존 안인가, 존 하나 합계가 kMaxPerZone 이하인가.
// 2차 가공: 몬스터 id 를 MonsterTable 행 주소로 잇고, 존마다 세울 순서(ZoneSpawnList)를 미리 만든다. 존 순서는 처음 나온 순서다.
void SpawnTable::PostLoad(const GameData& data)
{
    // 존마다 격자 배치할 (행 주소, 남은 수)와 정해진 자리.
    struct ZoneRows
    {
        Common::ZoneId zoneId{};
        std::vector<std::pair<const MonsterSpec*, int32_t>> grid;
        std::vector<ZoneSpawnList::Fixed> fixed;
    };
    std::vector<ZoneRows> zones;
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        // "spawns.csv:3" -- 오류 문구의 줄 위치(열 이름은 문구 안에 따로 적는다).
        const auto where = std::format("{}:{}", _fileName, _lines[static_cast<size_t>(index)]);
        const auto* const zone = data.Get<ZoneDef>(row.zone);
        const auto* const spec = data.Get<MonsterSpec>(row.monster);

        auto found = std::ranges::find(zones, row.zone, &ZoneRows::zoneId);
        if (found == zones.end())
        {
            found = zones.insert(zones.end(), ZoneRows{.zoneId = row.zone});
        }
        if (row.x)
        {
            // 한 마리면 그 점, 여러 마리면 그 점 둘레 원 위에 고르게(몰이 스폰). 오른쪽·위쪽 끝은 존에 들지 않는다(ZoneDef::Contains).
            const Common::Position offset{*row.x, *row.y};
            const auto radius = row.radius.value_or(0.0f);
            const std::optional<std::chrono::milliseconds> respawn =
                row.respawnMs ? std::optional{std::chrono::milliseconds{*row.respawnMs}} : std::nullopt;
            const auto width = zone->xMax - zone->xMin;
            const auto height = zone->yMax - zone->yMin;
            for (const auto ring : std::views::iota(0, row.count))
            {
                const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(ring) / static_cast<float>(row.count);
                const Common::Position at = row.count == 1
                    ? offset
                    : Common::Position{offset.x + radius * std::cos(angle), offset.y + radius * std::sin(angle)};
                if (at.x < 0.0f || at.x >= width)
                {
                    Fail(std::format("{} x 존 {} 가로({}) 밖이다(x {}, radius {})", where, row.zone.Value(), width, offset.x, radius));
                }
                if (at.y < 0.0f || at.y >= height)
                {
                    Fail(std::format("{} y 존 {} 세로({}) 밖이다(y {}, radius {})", where, row.zone.Value(), height, offset.y, radius));
                }
                found->fixed.push_back(ZoneSpawnList::Fixed{spec, at, respawn});
            }
        }
        else
        {
            found->grid.emplace_back(spec, row.count);
        }

        const auto total = std::ranges::fold_left(found->grid | std::views::values, int64_t{0}, std::plus{})
            + static_cast<int64_t>(found->fixed.size());
        if (total > ZoneSpawnList::kMaxPerZone)
        {
            Fail(std::format("{} count 존 {} 의 몬스터가 {} 를 넘는다", where, row.zone.Value(), ZoneSpawnList::kMaxPerZone));
        }
    }

    // 존마다 한 마리씩 돌아가며 꺼내 세울 순서를 만든다.
    _specs.reserve(zones.size());
    for (auto& [zoneId, left, fixed] : zones)
    {
        auto& list = _specs.emplace_back(ZoneSpawnList{.zoneId = zoneId, .fixed = std::move(fixed)});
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
