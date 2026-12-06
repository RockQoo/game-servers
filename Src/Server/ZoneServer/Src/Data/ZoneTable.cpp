#include "pch.h"
#include "Data/GameData.h"

#include "Zone/AoiGrid.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

// zones.csv 의 사람 코드. 형식·범위·id 겹침은 생성된 ZoneTable::Load(Shared/Schema/game-data.yml).

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

// 표 안: 같은 칸에 두 존, 존마다 다른 한 변, 시야 칸의 배수가 아닌 한 변, 빈 표, 격자의 빈 칸. 그 뒤 좌표 범위(ZoneDef)를 만든다.
void ZoneTable::OnLoaded(const Core::CsvFile&)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        for (const auto& earlier : std::span(_rows).first(at))
        {
            if (earlier.column == row.column && earlier.row == row.row)
            {
                Fail(std::format("{} 칸 ({},{}) 에 존 {} 이 이미 있다", Where(at, "column"), row.column, row.row, earlier.id.Value()));
            }
            if (earlier.size != row.size)
            {
                Fail(std::format("{} 한 변 {} 이 존 {} 의 {} 와 다르다(모든 존이 같아야 한다)", Where(at, "size"), row.size,
                                 earlier.id.Value(), earlier.size));
            }
        }
        if (std::fmod(row.size, AoiGrid::kCellSize) != 0.0f)
        {
            Fail(std::format("{} 한 변 {} 이 시야 칸 {} 의 배수가 아니다", Where(at, "size"), row.size, AoiGrid::kCellSize));
        }
    }

    if (_rows.empty())
    {
        Fail(std::format("{} 에 존이 하나도 없다", _fileName));
    }

    // 격자는 열 x 행을 빈칸 없이 채운다 -- 빈 칸이 있으면 그 자리로 걸어간 플레이어가 받을 존이 없다.
    const auto columns = std::ranges::max(_rows, {}, &ZoneRow::column).column + 1;
    const auto rows = std::ranges::max(_rows, {}, &ZoneRow::row).row + 1;
    if (static_cast<int64_t>(_rows.size()) != static_cast<int64_t>(columns) * rows)
    {
        Fail(std::format("{} 격자 {}x{} 에 빈 칸이 있다(존 {}개)", _fileName, columns, rows, _rows.size()));
    }

    _specs.reserve(_rows.size());
    for (const auto& row : _rows)
    {
        ZoneDef def{};
        def.zoneId = row.id;
        def.xMin = static_cast<float>(row.column) * row.size;
        def.xMax = def.xMin + row.size;
        // 행 0 이 위쪽이다 -- y 는 위로 늘므로 행 번호가 클수록 y 가 작다.
        def.yMax = static_cast<float>(rows - row.row) * row.size;
        def.yMin = def.yMax - row.size;
        _specs.push_back(def);
    }
    std::ranges::sort(_specs, {}, &ZoneDef::zoneId);
}
