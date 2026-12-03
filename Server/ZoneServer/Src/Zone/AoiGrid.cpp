#include "pch.h"
#include "Zone/AoiGrid.h"

namespace
{
    [[nodiscard]] int32_t CellCount(const float length, const float cellSize)
    {
        return std::max(1, static_cast<int32_t>(std::ceil(length / cellSize)));
    }
}

AoiGrid::AoiGrid(const float xMin, const float xMax, const float yMin, const float yMax, const float cellSize)
    : _xMin(xMin)
    , _yMin(yMin)
    , _cellSize(cellSize)
    , _columns(CellCount(xMax - xMin, cellSize))
    , _rows(CellCount(yMax - yMin, cellSize))
    , _cells(static_cast<size_t>(_columns) * static_cast<size_t>(_rows))
{
}

AoiGrid::Cell AoiGrid::CellOf(const float x, const float y) const noexcept
{
    // NaN 은 이동 검증(PlayerStreamHandler::HandleMove)이 막아서 여기 오지 않는다.
    const auto column = static_cast<int32_t>(std::floor((x - _xMin) / _cellSize));
    const auto row = static_cast<int32_t>(std::floor((y - _yMin) / _cellSize));
    return Cell{std::clamp(column, 0, _columns - 1), std::clamp(row, 0, _rows - 1)};
}

template <typename TFunc>
void AoiGrid::ForEachCellAround(const Cell center, const std::optional<Cell> skip, TFunc&& func) const
{
    for (const auto [dRow, dColumn] : std::views::cartesian_product(std::views::iota(-1, 2), std::views::iota(-1, 2)))
    {
        const Cell cell{center.column + dColumn, center.row + dRow};
        if (cell.column < 0 || cell.column >= _columns || cell.row < 0 || cell.row >= _rows)
        {
            continue;
        }
        if (skip && skip->IsNear(cell))
        {
            continue;
        }
        func(cell);
    }
}

void AoiGrid::AppendUnits(const Cell cell, const Common::UnitId exclude, std::vector<Unit::SPtr>& out) const
{
    for (const auto& unit : Cells()[cell.row, cell.column])
    {
        if (unit->GetUnitId() != exclude)
        {
            out.push_back(unit);
        }
    }
}

std::vector<Unit::SPtr> AoiGrid::Enter(const Unit::SPtr& unit, const float x, const float y)
{
    const auto unitId = unit->GetUnitId();
    if (_cellOfUnit.contains(unitId))
    {
        // 같은 유닛이 두 번 들어오지 않는다(편입은 한 번). 들어왔다면 위치만 맞추고, 그 차이는 다음 Move 가 알린다.
        return {};
    }

    const auto cell = CellOf(x, y);
    Cells()[cell.row, cell.column].push_back(unit);
    _cellOfUnit.emplace(unitId, cell);

    std::vector<Unit::SPtr> seen;
    ForEachCellAround(cell, std::nullopt, [&](const Cell around) { AppendUnits(around, unitId, seen); });
    return seen;
}

std::vector<Unit::SPtr> AoiGrid::Leave(const Common::UnitId unitId)
{
    const auto found = _cellOfUnit.find(unitId);
    if (found == _cellOfUnit.end())
    {
        return {};
    }

    const auto cell = found->second;
    _cellOfUnit.erase(found);
    std::erase_if(Cells()[cell.row, cell.column], [unitId](const auto& unit) { return unit->GetUnitId() == unitId; });

    std::vector<Unit::SPtr> lost;
    ForEachCellAround(cell, std::nullopt, [&](const Cell around) { AppendUnits(around, unitId, lost); });
    return lost;
}

std::optional<AoiGrid::MoveResult> AoiGrid::Move(const Common::UnitId unitId, const float x, const float y)
{
    const auto found = _cellOfUnit.find(unitId);
    if (found == _cellOfUnit.end())
    {
        return std::nullopt;
    }

    const auto from = found->second;
    const auto to = CellOf(x, y);
    if (from == to)
    {
        return std::nullopt;
    }

    // 옮긴다. 칸 안 순서는 의미가 없어서 찾은 자리를 맨 뒤와 바꿔 지운다.
    auto& fromUnits = Cells()[from.row, from.column];
    const auto it = std::ranges::find_if(fromUnits, [unitId](const auto& unit) { return unit->GetUnitId() == unitId; });
    auto unit = std::move(*it);
    *it = std::move(fromUnits.back());
    fromUnits.pop_back();
    Cells()[to.row, to.column].push_back(std::move(unit));
    found->second = to;

    // 둘레의 차집합만 본다 -- 한 칸 옮기면 9칸 중 3칸(대각선이면 5칸)만 바뀐다.
    MoveResult result;
    ForEachCellAround(from, to, [&](const Cell cell) { AppendUnits(cell, unitId, result.lost); });
    ForEachCellAround(to, from, [&](const Cell cell) { AppendUnits(cell, unitId, result.gained); });
    return result;
}

std::vector<Unit::SPtr> AoiGrid::Near(const Common::UnitId unitId) const
{
    const auto found = _cellOfUnit.find(unitId);
    if (found == _cellOfUnit.end())
    {
        return {};
    }

    std::vector<Unit::SPtr> nearUnits;
    ForEachCellAround(found->second, std::nullopt, [&](const Cell cell) { AppendUnits(cell, Common::UnitId{}, nearUnits); });
    return nearUnits;
}
