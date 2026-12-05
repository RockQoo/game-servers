#include "pch.h"
#include "Data/ZoneTable.h"

#include "Zone/AoiGrid.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(const std::string& message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, message);
    }

    constexpr int64_t kMaxGrid = 64;
}

void ZoneTable::Load(const Core::CsvFile& file)
{
    _fileName = file.Name();
    _rows.reserve(file.Rows().size());
    for (const auto& line : file.Rows())
    {
        const Row row{
            .zoneId = Common::ZoneId{static_cast<uint32_t>(line.Int("id", 1, 10'000))},
            .column = line.Int("column", 0, kMaxGrid - 1),
            .row = line.Int("row", 0, kMaxGrid - 1),
            .size = line.Float("size", AoiGrid::kCellSize, 10'000.0f),
        };
        for (const auto& earlier : _rows)
        {
            if (earlier.zoneId == row.zoneId)
            {
                Fail(std::format("{} 존 {} 이 겹친다", line.Where("id"), row.zoneId.Value()));
            }
            if (earlier.column == row.column && earlier.row == row.row)
            {
                Fail(std::format("{} 칸 ({},{}) 에 존 {} 이 이미 있다", line.Where("column"), row.column, row.row,
                                 earlier.zoneId.Value()));
            }
            if (earlier.size != row.size)
            {
                Fail(std::format("{} 한 변 {} 이 존 {} 의 {} 와 다르다(모든 존이 같아야 한다)", line.Where("size"), row.size,
                                 earlier.zoneId.Value(), earlier.size));
            }
        }
        if (std::fmod(row.size, AoiGrid::kCellSize) != 0.0f)
        {
            Fail(std::format("{} 한 변 {} 이 시야 칸 {} 의 배수가 아니다", line.Where("size"), row.size, AoiGrid::kCellSize));
        }
        _rows.push_back(row);
    }
}

void ZoneTable::PostLoad(const GameData&)
{
    if (_rows.empty())
    {
        Fail(std::format("{} 에 존이 하나도 없다", _fileName));
    }

    // 격자는 열 x 행을 빈칸 없이 채운다 -- 빈 칸이 있으면 그 자리로 걸어간 플레이어가 받을 존이 없다.
    const auto columns = std::ranges::max(_rows, {}, &Row::column).column + 1;
    const auto rows = std::ranges::max(_rows, {}, &Row::row).row + 1;
    if (static_cast<int64_t>(_rows.size()) != columns * rows)
    {
        Fail(std::format("{} 격자 {}x{} 에 빈 칸이 있다(존 {}개)", _fileName, columns, rows, _rows.size()));
    }

    _zones.reserve(_rows.size());
    for (const auto& row : _rows)
    {
        ZoneDef def{};
        def.zoneId = row.zoneId;
        def.xMin = static_cast<float>(row.column) * row.size;
        def.xMax = def.xMin + row.size;
        // 행 0 이 위쪽이다 -- y 는 위로 늘므로 행 번호가 클수록 y 가 작다.
        def.yMax = static_cast<float>(rows - row.row) * row.size;
        def.yMin = def.yMax - row.size;
        _zones.push_back(def);
    }
    std::ranges::sort(_zones, {}, &ZoneDef::zoneId);
}

const ZoneDef* ZoneTable::Find(const Common::ZoneId zoneId) const noexcept
{
    const auto found = std::ranges::find(_zones, zoneId, &ZoneDef::zoneId);
    return found != _zones.end() ? &*found : nullptr;
}
