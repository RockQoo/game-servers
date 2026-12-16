#pragma once

#include "Unit/Unit.h"

#include "Server/Common/Gen/Aoi.h"
#include "Server/Core/Src/Sync/RwLocked.h"

// 시야 격자(Docs/near-far.html). 칸 거리 1(3x3) = Near, 2(5x5 테두리) = Far, 출현·사라짐은 5x5 경계. 관계가 대칭이라
// 출현·사라짐 통지가 양쪽으로 짝이 맞는다. 쓰기는 TICK 레인 하나(Zone::UpdateAoi), 읽기는 BASIC·병렬 틱이라 RwLocked 다.
// 잠금 순서는 격자 -> 유닛 이동 모델 하나뿐이다: 이동 모델을 쥔 채 격자를 잡는 곳이 없어야 한다.
// 전제: 병렬 유닛 틱 동안 격자에 쓰지 않는다 -- 대상 찾기(MonsterAiComponent)가 ForEachNear 로 받은 포인터를 잠금 밖에서 쓴다.
// 존 경계 너머는 모른다: Zone 이 격자를 띠(Common::kGhostBand)만큼 넓히고 고스트를 넣어 평소 유닛처럼 다룬다.
class AoiGrid final
{
public:
    using RwLocked = Core::RwLocked<AoiGrid>;

    // 플레이어 기술이 닿는 곳 + 여유보다 크다: 때릴 수 있는 대상은 언제나 Near 안에 있다(Zone.cpp static_assert).
    static constexpr float kCellSize = Common::kAoiCellSize;
    // 3x3
    static constexpr int32_t kNearRadius = 1;
    // 5x5
    static constexpr int32_t kViewRadius = 2;

    enum class ERange : uint8_t
    {
        Near,
        Far,
    };

    // 칸(열·행). 시야는 두 칸의 거리만으로 정해진다(RangeBetween).
    struct Cell
    {
        int32_t column{};
        int32_t row{};

        [[nodiscard]] constexpr bool operator==(const Cell&) const noexcept = default;

        [[nodiscard]] constexpr int32_t DistanceTo(const Cell& other) const noexcept
        {
            return std::max(std::abs(column - other.column), std::abs(row - other.row));
        }
    };

    // 거리 1 이하 Near, 2 이하 Far, 그 밖은 안 보임.
    [[nodiscard]] static constexpr std::optional<ERange> RangeBetween(const Cell a, const Cell b) noexcept
    {
        const auto distance = a.DistanceTo(b);
        if (distance <= kNearRadius)
        {
            return ERange::Near;
        }
        return distance <= kViewRadius ? std::optional{ERange::Far} : std::nullopt;
    }

    AoiGrid(const float xMin, const float xMax, const float yMin, const float yMax,
            const float cellSize = kCellSize);

    // 새로 서로 보이게 된 유닛들(자기 제외). 이미 있으면 빈 목록.
    [[nodiscard]] std::vector<Unit::SPtr> Enter(const Unit::SPtr& unit, const float x, const float y);

    // 그동안 서로 보던 유닛들(자기 제외).
    [[nodiscard]] std::vector<Unit::SPtr> Leave(const Common::UnitId unitId);

    // 고스트 <-> 진짜를 칸 그대로 바꿔 끼운다(존 이동 깜빡임 방지). 아무에게도 알리지 않아 보던 사람은 계속 본다.
    bool TryReplace(const Unit::SPtr& unit);

    // 칸이 바뀌었을 때만 값이 있다. promotedUnits(Far -> Near)는 Far 동안 묵은 상태를 다시 보내야 해서 따로 둔다.
    // Near -> Far 는 따로 알리지 않는다(받는 쪽은 덜 자주 받게 될 뿐이다).
    struct MoveResult
    {
        Cell from;
        Cell to;
        std::vector<Unit::SPtr> lostUnits;
        std::vector<Unit::SPtr> gainedUnits;
        std::vector<Unit::SPtr> promotedUnits;
    };
    [[nodiscard]] std::optional<MoveResult> Move(const Common::UnitId unitId, const float x, const float y);

    // 자기 포함.
    [[nodiscard]] std::vector<Unit::SPtr> Near(const Common::UnitId unitId) const;

    // 좌표가 든 칸의 Near(3x3). 시전자가 칸을 옮긴 뒤에도 고정된 판정 자리 둘레를 찾는다.
    [[nodiscard]] std::vector<Unit::SPtr> NearAt(const float x, const float y) const;

    // 자기 포함.
    [[nodiscard]] std::vector<Unit::SPtr> Visible(const Common::UnitId unitId) const;

    // Visible 의 목록 없는 판(자기는 Near). 유닛마다 부르는 곳에서 목록 할당·shared_ptr 복사를 피한다.
    template <typename TFunc>
    void ForEachVisible(const Common::UnitId unitId, TFunc&& func) const;

    // Near 의 목록 없는 판(자기 포함). 몬스터마다 틱마다 부르는 곳(대상 찾기)에서 쓴다.
    template <typename TFunc>
    void ForEachNear(const Common::UnitId unitId, TFunc&& func) const;

    [[nodiscard]] bool Contains(const Common::UnitId unitId) const { return _unitCells.contains(unitId); }
    [[nodiscard]] std::optional<Cell> FindCell(const Common::UnitId unitId) const;

    // 칸 번호(0 ~ CellCount() - 1). 칸마다 값을 두는 표를 vector 로 만들 때 쓴다.
    [[nodiscard]] size_t CellCount() const noexcept { return _cells.size(); }
    [[nodiscard]] size_t IndexOf(const Cell cell) const noexcept
    {
        return (static_cast<size_t>(cell.row) * static_cast<size_t>(_columns)) + static_cast<size_t>(cell.column);
    }

    // center 에서 보이는 칸(5x5, 격자 안)마다 func(cell, range).
    template <typename TFunc>
    void ForEachCellInView(const Cell center, TFunc&& func) const;

    // 유닛이 있는 칸마다 func(cell, units).
    template <typename TFunc>
    void ForEachOccupiedCell(TFunc&& func) const;

    // 고스트 포함(고스트는 컨테이너에 없다).
    [[nodiscard]] Unit::SPtr Find(const Common::UnitId unitId) const;
    [[nodiscard]] size_t Size() const noexcept { return _unitCells.size(); }

private:
    // 존 밖 좌표는 가장 가까운 칸으로 붙인다: 경계를 막 넘어 존 이동을 기다리는 동안에도 격자에 남게.
    [[nodiscard]] Cell CellOf(const float x, const float y) const noexcept;

    [[nodiscard]] auto Cells() noexcept { return std::mdspan(_cells.data(), _rows, _columns); }
    [[nodiscard]] auto Cells() const noexcept { return std::mdspan(_cells.data(), _rows, _columns); }

    // skip 에서도 거리 radius 이하인 칸은 뺀다(차집합 -- 칸 이동의 lostUnits/gainedUnits).
    template <typename TFunc>
    void ForEachCellAround(const Cell center, const int32_t radius, const std::optional<Cell> skip, TFunc&& func) const;

    void AppendUnits(const Cell cell, const Common::UnitId exclude, std::vector<Unit::SPtr>& outUnits) const;

    const float _xMin;
    const float _yMin;
    const float _cellSize;
    const int32_t _columns;
    const int32_t _rows;

    // 칸 하나에 몇 명뿐이라 벡터에서 지우는 것(swap-pop)이 맵보다 싸다.
    std::vector<std::vector<Unit::SPtr>> _cells;
    std::unordered_map<Common::UnitId, Cell> _unitCells;
};

template <typename TFunc>
void AoiGrid::ForEachCellAround(const Cell center, const int32_t radius, const std::optional<Cell> skip,
                                TFunc&& func) const
{
    const auto offsets = std::views::iota(-radius, radius + 1);
    for (const auto [dRow, dColumn] : std::views::cartesian_product(offsets, offsets))
    {
        const Cell cell{center.column + dColumn, center.row + dRow};
        if (cell.column < 0 || cell.column >= _columns || cell.row < 0 || cell.row >= _rows)
        {
            continue;
        }
        if (skip && skip->DistanceTo(cell) <= radius)
        {
            continue;
        }
        func(cell);
    }
}

template <typename TFunc>
void AoiGrid::ForEachVisible(const Common::UnitId unitId, TFunc&& func) const
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return;
    }
    ForEachCellInView(found->second, [&](const Cell cell, const ERange range)
    {
        for (const auto& unit : Cells()[cell.row, cell.column])
        {
            func(static_cast<const Unit&>(*unit), range);
        }
    });
}

template <typename TFunc>
void AoiGrid::ForEachCellInView(const Cell center, TFunc&& func) const
{
    ForEachCellAround(center, kViewRadius, std::nullopt, [&](const Cell cell)
    {
        func(cell, center.DistanceTo(cell) <= kNearRadius ? ERange::Near : ERange::Far);
    });
}

template <typename TFunc>
void AoiGrid::ForEachOccupiedCell(TFunc&& func) const
{
    for (int32_t row = 0; row < _rows; ++row)
    {
        for (int32_t column = 0; column < _columns; ++column)
        {
            const auto& units = Cells()[row, column];
            if (!units.empty())
            {
                func(Cell{column, row}, std::span<const Unit::SPtr>{units});
            }
        }
    }
}

template <typename TFunc>
void AoiGrid::ForEachNear(const Common::UnitId unitId, TFunc&& func) const
{
    const auto found = _unitCells.find(unitId);
    if (found == _unitCells.end())
    {
        return;
    }
    ForEachCellAround(found->second, kNearRadius, std::nullopt, [&](const Cell cell)
    {
        for (const auto& unit : Cells()[cell.row, cell.column])
        {
            func(static_cast<const Unit&>(*unit));
        }
    });
}
