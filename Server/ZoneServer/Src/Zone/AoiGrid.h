#pragma once

#include "Unit/Unit.h"

#include "Server/Core/Src/Sync/RwLocked.h"

// 존 하나의 시야(AOI) 격자. 존 사각형을 kCellSize 칸으로 나누고, **둘레 3x3 칸 안에 있으면 서로 보인다.**
// 보이는 관계는 대칭이다(A 가 B 를 보면 B 도 A 를 본다) -- 그래서 출현·사라짐 통지가 양쪽으로 정확히 짝이 맞는다.
//
// 왜 격자인가: 존 전원에게 보내던 이동 통지를 둘레에만 보낸다. 사람이 고르게 퍼져 있으면 받는 사람이
// 존 인원의 9/64(8x8 칸 존, 존 한 변 200) 이하로 줄고, 몰려 있지 않을수록 더 준다. 칸 이동은 드물어서(25 단위마다 한 번)
// 갱신 비용은 칸이 바뀐 유닛만 낸다.
//
// **쓰기는 TICK 레인 하나뿐이다**(Zone::UpdateAoi, 병렬 틱이 끝난 뒤). 읽기는 BASIC(이동·전투 통지 대상)과
// 병렬 틱(몬스터의 대상 찾기)이 한다. 그래서 `RwLocked` 로 감싼다. 잠금 순서는 **격자 -> 유닛 이동 모델**
// 하나뿐이다 -- 이동 모델을 쥔 채 격자를 잡는 곳이 없어야 한다.
//
// **존 경계를 넘어 보지 않는다.** 옆 존(다른 프로세스일 수 있다)의 유닛은 경계 바로 너머에 있어도
// 안 보인다. 심리스 시야는 경계 근처 유닛을 옆 존에 복제(ghost)해야 하는데 그 범위는 하지 않았다.
class AoiGrid final
{
public:
    using RwLocked = Core::RwLocked<AoiGrid>;

    // 원거리 사거리(20)보다 크다 -- 때릴 수 있는 대상은 언제나 둘레 3x3 안에 있다.
    static constexpr float kCellSize = 25.0f;

    AoiGrid(const float xMin, const float xMax, const float yMin, const float yMax,
            const float cellSize = kCellSize);

    // 넣고, 새로 서로 보이게 된 유닛들(자기 제외)을 돌려준다. 이미 있으면 Move 와 같다(빈 목록).
    [[nodiscard]] std::vector<Unit::SPtr> Enter(const Unit::SPtr& unit, const float x, const float y);

    // 빼고, 그동안 서로 보던 유닛들(자기 제외)을 돌려준다. 없던 유닛이면 빈 목록.
    [[nodiscard]] std::vector<Unit::SPtr> Leave(const Common::UnitId unitId);

    // 칸이 바뀌었을 때만 값이 있다: 더는 안 보이는 유닛(lost)과 새로 보이는 유닛(gained). 자기 제외.
    struct MoveResult
    {
        std::vector<Unit::SPtr> lost;
        std::vector<Unit::SPtr> gained;
    };
    [[nodiscard]] std::optional<MoveResult> Move(const Common::UnitId unitId, const float x, const float y);

    // 이 유닛을 보는 유닛들(자기 포함). 격자에 없으면 빈 목록.
    [[nodiscard]] std::vector<Unit::SPtr> Near(const Common::UnitId unitId) const;

    // Near 와 같은 유닛들을 목록을 만들지 않고 차례로 func(const Unit&) 에 넘긴다(자기 포함). 틱 끝에 이동 통지를
    // 모을 때처럼 유닛마다 부르면 Near 는 목록 할당과 shared_ptr 복사가 그 수만큼 생긴다.
    template <typename TFunc>
    void ForEachNear(const Common::UnitId unitId, TFunc&& func) const;

    [[nodiscard]] bool Contains(const Common::UnitId unitId) const { return _cellOfUnit.contains(unitId); }
    [[nodiscard]] size_t Size() const noexcept { return _cellOfUnit.size(); }

private:
    struct Cell
    {
        int32_t column{};
        int32_t row{};

        [[nodiscard]] constexpr bool operator==(const Cell&) const noexcept = default;

        // 둘레 3x3 안인가. 보이는 관계의 정의 그 자체다.
        [[nodiscard]] constexpr bool IsNear(const Cell& other) const noexcept
        {
            return std::abs(column - other.column) <= 1 && std::abs(row - other.row) <= 1;
        }
    };

    // 존 밖 좌표는 가장 가까운 칸으로 붙인다(경계를 막 넘어 존 이동을 기다리는 동안에도 격자에 남는다).
    [[nodiscard]] Cell CellOf(const float x, const float y) const noexcept;

    // 칸 배열을 [행, 열]로 본다.
    [[nodiscard]] auto Cells() noexcept { return std::mdspan(_cells.data(), _rows, _columns); }
    [[nodiscard]] auto Cells() const noexcept { return std::mdspan(_cells.data(), _rows, _columns); }

    // center 둘레 3x3 칸 중 격자 안의 것들. skip 둘레에도 드는 칸은 뺀다(차집합 -- 칸 이동의 lost/gained).
    template <typename TFunc>
    void ForEachCellAround(const Cell center, const std::optional<Cell> skip, TFunc&& func) const;

    void AppendUnits(const Cell cell, const Common::UnitId exclude, std::vector<Unit::SPtr>& out) const;

    const float _xMin;
    const float _yMin;
    const float _cellSize;
    const int32_t _columns;
    const int32_t _rows;

    // 칸마다 그 칸의 유닛들. 칸 하나에 몇 명뿐이라 벡터에서 지우는 것(swap-pop)이 맵보다 싸다.
    std::vector<std::vector<Unit::SPtr>> _cells;
    std::unordered_map<Common::UnitId, Cell> _cellOfUnit;
};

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

template <typename TFunc>
void AoiGrid::ForEachNear(const Common::UnitId unitId, TFunc&& func) const
{
    const auto found = _cellOfUnit.find(unitId);
    if (found == _cellOfUnit.end())
    {
        return;
    }
    ForEachCellAround(found->second, std::nullopt, [&](const Cell cell)
    {
        for (const auto& unit : Cells()[cell.row, cell.column])
        {
            func(static_cast<const Unit&>(*unit));
        }
    });
}
