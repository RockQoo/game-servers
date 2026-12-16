#include "pch.h"
#include "Zone/AoiGrid.h"

namespace
{
    [[nodiscard]] int32_t CellsAlong(const float length, const float cellSize)
    {
        return std::max(1, static_cast<int32_t>(std::ceil(length / cellSize)));
    }
}

AoiGrid::AoiGrid(const float xMin, const float xMax, const float yMin, const float yMax, const float cellSize)
    : _xMin(xMin)
    , _yMin(yMin)
    , _cellSize(cellSize)
    , _columns(CellsAlong(xMax - xMin, cellSize))
    , _rows(CellsAlong(yMax - yMin, cellSize))
    , _cells(static_cast<size_t>(_columns) * static_cast<size_t>(_rows))
{
}

AoiGrid::Cell AoiGrid::CellOf(const float x, const float y) const noexcept
{
    // NaN 은 이동 검증(MoveValidator)이 막아서 여기 오지 않는다.
    const auto column = static_cast<int32_t>(std::floor((x - _xMin) / _cellSize));
    const auto row = static_cast<int32_t>(std::floor((y - _yMin) / _cellSize));
    return Cell{std::clamp(column, 0, _columns - 1), std::clamp(row, 0, _rows - 1)};
}

void AoiGrid::AppendUnits(const Cell cell, const Common::UnitId exclude, std::vector<Unit::SPtr>& outUnits) const
{
    for (const auto& unit : Cells()[cell.row, cell.column])
    {
        if (unit->GetUnitId() != exclude)
        {
            outUnits.push_back(unit);
        }
    }
}

Unit::SPtr AoiGrid::Find(const Common::UnitId unitId) const
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return nullptr;
    }
    const auto& units = Cells()[found->second.row, found->second.column];
    const auto unit = std::ranges::find(units, unitId, &Unit::GetUnitId);
    return unit != units.end() ? *unit : nullptr;
}

std::vector<Unit::SPtr> AoiGrid::Enter(const Unit::SPtr& unit, const float x, const float y)
{
    const auto unitId = unit->GetUnitId();
    const auto cell = CellOf(x, y);
    if (!_unitCells.try_emplace(unitId, cell).second)
    {
        // 편입은 한 번이라 오지 않는다. 오면 위치만 맞추고 그 차이는 다음 Move 가 알린다.
        return {};
    }
    Cells()[cell.row, cell.column].push_back(unit);

    std::vector<Unit::SPtr> seenUnits;
    ForEachCellAround(cell, kViewRadius, std::nullopt,
                      [&](const Cell around) { AppendUnits(around, unitId, seenUnits); });
    return seenUnits;
}

bool AoiGrid::TryReplace(const Unit::SPtr& unit)
{
    const auto found = _unitCells.find(unit->GetUnitId());
    if (found == _unitCells.end())
    {
        return false;
    }

    auto& units = Cells()[found->second.row, found->second.column];
    const auto slot = std::ranges::find_if(units, [&](const auto& other)
    {
        return other->GetUnitId() == unit->GetUnitId();
    });
    *slot = unit;
    return true;
}

std::vector<Unit::SPtr> AoiGrid::Leave(const Common::UnitId unitId)
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return {};
    }

    const auto cell = found->second;
    _unitCells.erase(found);
    std::erase_if(Cells()[cell.row, cell.column], [unitId](const auto& unit) { return unit->GetUnitId() == unitId; });

    std::vector<Unit::SPtr> lostUnits;
    ForEachCellAround(cell, kViewRadius, std::nullopt,
                      [&](const Cell around) { AppendUnits(around, unitId, lostUnits); });
    return lostUnits;
}

std::optional<AoiGrid::Cell> AoiGrid::FindCell(const Common::UnitId unitId) const
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return std::nullopt;
    }
    return found->second;
}

std::optional<AoiGrid::MoveResult> AoiGrid::Move(const Common::UnitId unitId, const float x, const float y)
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return std::nullopt;
    }

    const auto from = found->second;
    const auto to = CellOf(x, y);
    if (from == to)
    {
        return std::nullopt;
    }

    // 칸 안 순서는 의미가 없어 찾은 자리를 맨 뒤와 바꿔 지운다.
    auto& fromUnits = Cells()[from.row, from.column];
    const auto it = std::ranges::find_if(fromUnits, [unitId](const auto& unit) { return unit->GetUnitId() == unitId; });
    auto unit = std::move(*it);
    *it = std::move(fromUnits.back());
    fromUnits.pop_back();
    Cells()[to.row, to.column].push_back(std::move(unit));
    found->second = to;

    // 둘레의 차집합만 본다 -- 한 칸 옮기면 25칸 중 5칸(대각선이면 9칸)만 바뀐다.
    MoveResult result{.from = from, .to = to};
    ForEachCellAround(from, kViewRadius, to, [&](const Cell cell) { AppendUnits(cell, unitId, result.lostUnits); });
    ForEachCellAround(to, kViewRadius, from, [&](const Cell cell) { AppendUnits(cell, unitId, result.gainedUnits); });
    // 새 Near 중 예전엔 Far 였던 칸. 예전에도 Near 였으면 그대로고, 예전에 안 보였으면 gainedUnits 에 있다.
    ForEachCellAround(to, kNearRadius, std::nullopt, [&](const Cell cell)
    {
        if (from.DistanceTo(cell) > kNearRadius && from.DistanceTo(cell) <= kViewRadius)
        {
            AppendUnits(cell, unitId, result.promotedUnits);
        }
    });
    return result;
}

std::vector<Unit::SPtr> AoiGrid::Near(const Common::UnitId unitId) const
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return {};
    }

    std::vector<Unit::SPtr> nearUnits;
    ForEachCellAround(found->second, kNearRadius, std::nullopt,
                      [&](const Cell cell) { AppendUnits(cell, Common::UnitId{}, nearUnits); });
    return nearUnits;
}

std::vector<Unit::SPtr> AoiGrid::NearAt(const float x, const float y) const
{
    std::vector<Unit::SPtr> nearUnits;
    ForEachCellAround(CellOf(x, y), kNearRadius, std::nullopt,
                      [&](const Cell cell) { AppendUnits(cell, Common::UnitId{}, nearUnits); });
    return nearUnits;
}

std::vector<Unit::SPtr> AoiGrid::Visible(const Common::UnitId unitId) const
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return {};
    }

    std::vector<Unit::SPtr> visibleUnits;
    ForEachCellAround(found->second, kViewRadius, std::nullopt,
                      [&](const Cell cell) { AppendUnits(cell, Common::UnitId{}, visibleUnits); });
    return visibleUnits;
}
