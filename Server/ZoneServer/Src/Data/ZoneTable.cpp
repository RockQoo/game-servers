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

    struct Cell
    {
        Common::ZoneId zoneId{};
        int64_t column{};
        int64_t row{};
        float size{};
        size_t line{};
    };
}

ZoneTable ZoneTable::Load(const std::string& path)
{
    return Build(Core::CsvFile::Load(path));
}

ZoneTable ZoneTable::Parse(const std::string_view csv)
{
    return Build(Core::CsvFile::Parse(csv, "zones.csv"));
}

ZoneTable ZoneTable::Build(const Core::CsvFile& file)
{
    constexpr int64_t kMaxGrid = 64;

    std::vector<Cell> cells;
    cells.reserve(file.Rows().size());
    for (const auto& row : file.Rows())
    {
        const Cell cell{
            .zoneId = Common::ZoneId{static_cast<uint32_t>(row.Int("id", 1, 10'000))},
            .column = row.Int("column", 0, kMaxGrid - 1),
            .row = row.Int("row", 0, kMaxGrid - 1),
            .size = row.Float("size", AoiGrid::kCellSize, 10'000.0f),
            .line = row.Line(),
        };
        for (const auto& earlier : cells)
        {
            if (earlier.zoneId == cell.zoneId)
            {
                Fail(std::format("{} 존 {} 이 겹친다({}줄)", row.Where("id"), cell.zoneId.Value(), earlier.line));
            }
            if (earlier.column == cell.column && earlier.row == cell.row)
            {
                Fail(std::format("{} 칸 ({},{}) 에 존 {} 이 이미 있다", row.Where("column"), cell.column, cell.row,
                                 earlier.zoneId.Value()));
            }
            if (earlier.size != cell.size)
            {
                Fail(std::format("{} 한 변 {} 이 존 {} 의 {} 와 다르다(모든 존이 같아야 한다)", row.Where("size"), cell.size,
                                 earlier.zoneId.Value(), earlier.size));
            }
        }
        if (std::fmod(cell.size, AoiGrid::kCellSize) != 0.0f)
        {
            Fail(std::format("{} 한 변 {} 이 시야 칸 {} 의 배수가 아니다", row.Where("size"), cell.size, AoiGrid::kCellSize));
        }
        cells.push_back(cell);
    }
    if (cells.empty())
    {
        Fail(std::format("{} 에 존이 하나도 없다", file.Name()));
    }

    // 격자는 열 x 행을 빈칸 없이 채운다 -- 빈 칸이 있으면 그 자리로 걸어간 플레이어가 받을 존이 없다.
    const auto columns = std::ranges::max(cells, {}, &Cell::column).column + 1;
    const auto rows = std::ranges::max(cells, {}, &Cell::row).row + 1;
    if (static_cast<int64_t>(cells.size()) != columns * rows)
    {
        Fail(std::format("{} 격자 {}x{} 에 빈 칸이 있다(존 {}개)", file.Name(), columns, rows, cells.size()));
    }

    ZoneTable table;
    table._zones.reserve(cells.size());
    for (const auto& cell : cells)
    {
        ZoneDef def{};
        def.zoneId = cell.zoneId;
        def.xMin = static_cast<float>(cell.column) * cell.size;
        def.xMax = def.xMin + cell.size;
        // 행 0 이 위쪽이다 -- y 는 위로 늘므로 행 번호가 클수록 y 가 작다.
        def.yMax = static_cast<float>(rows - cell.row) * cell.size;
        def.yMin = def.yMax - cell.size;
        table._zones.push_back(def);
    }
    std::ranges::sort(table._zones, {}, &ZoneDef::zoneId);
    return table;
}

const ZoneDef* ZoneTable::Find(const Common::ZoneId zoneId) const noexcept
{
    const auto found = std::ranges::find(_zones, zoneId, &ZoneDef::zoneId);
    return found != _zones.end() ? &*found : nullptr;
}
