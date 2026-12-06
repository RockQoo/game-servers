#pragma once

#include "Unit/Unit.h"

#include "Server/Common/Gen/Aoi.h"
#include "Server/Core/Src/Sync/RwLocked.h"

// 존 하나의 시야(AOI) 격자. 존 사각형을 kCellSize 칸으로 나누고, 둘레를 두 단계로 본다(칸 거리 = 가로·세로 칸 차이 중 큰 쪽).
//   Near (거리 kNearRadius 이하, 3x3)  -- 자세히: 이동은 틱마다, 공격·피격도 받는다
//   Far  (거리 kViewRadius 이하의 나머지, 5x5 테두리) -- 덜 자세히: 이동은 몇 틱에 한 번, 죽음·부활만
//   그 밖 -- 안 보인다. **출현·사라짐은 5x5(Near + Far) 경계로 정한다.**
// 보이는 관계와 단계는 대칭이다(A 가 B 를 Far 로 보면 B 도 A 를 Far 로 본다) -- 그래서 출현·사라짐 통지가 양쪽으로 정확히 짝이 맞는다.
//
// 왜 격자인가: 존 전원에게 보내던 이동 통지를 둘레에만 보낸다. 칸 이동은 드물어서(25 단위마다 한 번) 갱신 비용은 칸이
// 바뀐 유닛만 낸다. 왜 두 단계인가: 시야를 5x5 로 넓히면서 멀리 있는 16칸의 이동을 1/4 로만 보내, 같은 5x5 를 틱마다
// 다 보내는 것의 약 0.57 배로 넓은 시야를 얻는다(AoiGridTest [AOI], 8x8 칸 존에 200명 고르게).
//
// **쓰기는 TICK 레인 하나뿐이다**(Zone::UpdateAoi, 병렬 틱이 끝난 뒤). 읽기는 BASIC(이동·전투 통지 대상)과
// 병렬 틱(몬스터의 대상 찾기)이 한다. 그래서 `RwLocked` 로 감싼다. 잠금 순서는 **격자 -> 유닛 이동 모델**
// 하나뿐이다 -- 이동 모델을 쥔 채 격자를 잡는 곳이 없어야 한다.
//
// **존 경계 너머는 이 격자가 모른다.** 존(Zone)이 격자를 존 사각형보다 띠(Common::kGhostBand)만큼 넓게 만들고, 옆 존이 보내 준
// 복제(GhostUnit)를 그 띠에 넣는다. 격자에게는 고스트도 그냥 유닛이라 출현·이동·사라짐이 평소대로 나간다.
class AoiGrid final
{
public:
    using RwLocked = Core::RwLocked<AoiGrid>;

    // 원거리 사거리(20)보다 크다 -- 때릴 수 있는 대상은 언제나 둘레 3x3(Near) 안에 있다.
    // 값은 클라이언트(ZoneLayout.AoiCellSize)와 같은 원본 Shared/Schema/aoi.yml 의 Common::kAoiCellSize.
    static constexpr float kCellSize = Common::kAoiCellSize;
    static constexpr int32_t kNearRadius = 1;   // 3x3
    static constexpr int32_t kViewRadius = 2;   // 5x5

    enum class ERange : uint8_t
    {
        Near,
        Far,
    };

    AoiGrid(const float xMin, const float xMax, const float yMin, const float yMax,
            const float cellSize = kCellSize);

    // 넣고, 새로 서로 보이게 된(5x5) 유닛들(자기 제외)을 돌려준다. 이미 있으면 Move 와 같다(빈 목록).
    [[nodiscard]] std::vector<Unit::SPtr> Enter(const Unit::SPtr& unit, const float x, const float y);

    // 빼고, 그동안 서로 보던(5x5) 유닛들(자기 제외)을 돌려준다. 없던 유닛이면 빈 목록.
    [[nodiscard]] std::vector<Unit::SPtr> Leave(const Common::UnitId unitId);

    // 같은 id 의 유닛을 자리(칸) 그대로 바꿔 끼운다. 아무에게도 알리지 않는다 -- 보던 사람은 계속 본다. 고스트가 진짜 유닛이
    // 되거나(존 이동으로 들어옴) 진짜가 고스트가 될 때(존 이동으로 나감) 쓴다. 그 id 가 없으면 false.
    bool Replace(const Unit::SPtr& unit);

    // 칸이 바뀌었을 때만 값이 있다(자기 제외): 더는 안 보이는 유닛(lost), 새로 보이는 유닛(gained),
    // Far 에서 Near 로 들어온 유닛(promoted -- 서로 Far 로 보던 사이라 묵은 상태를 다시 보내야 한다).
    // Near 에서 Far 로 나간 것은 따로 알리지 않는다(받는 쪽은 덜 자주 받게 될 뿐이다).
    struct MoveResult
    {
        std::vector<Unit::SPtr> lost;
        std::vector<Unit::SPtr> gained;
        std::vector<Unit::SPtr> promoted;
    };
    [[nodiscard]] std::optional<MoveResult> Move(const Common::UnitId unitId, const float x, const float y);

    // 이 유닛을 Near(3x3)로 보는 유닛들(자기 포함). 공격 통지 대상, 몬스터의 대상 찾기. 격자에 없으면 빈 목록.
    [[nodiscard]] std::vector<Unit::SPtr> Near(const Common::UnitId unitId) const;

    // 이 유닛이 보이는(5x5, Near + Far) 유닛들(자기 포함). 처음 보여 줄 목록, 죽음·부활 통지 대상.
    [[nodiscard]] std::vector<Unit::SPtr> Visible(const Common::UnitId unitId) const;

    // Visible 과 같은 유닛들을 목록을 만들지 않고 차례로 func(const Unit&, ERange) 에 넘긴다(자기 포함, 자기는 Near).
    // 틱 끝에 이동 통지를 모을 때처럼 유닛마다 부르면 Visible 은 목록 할당과 shared_ptr 복사가 그 수만큼 생긴다.
    template <typename TFunc>
    void ForEachVisible(const Common::UnitId unitId, TFunc&& func) const;

    [[nodiscard]] bool Contains(const Common::UnitId unitId) const { return _cellOfUnit.contains(unitId); }

    // 격자에 든 그 유닛(고스트 포함). 없으면 nullptr. 경계 너머 공격이 고스트를 찾는 데 쓴다(고스트는 컨테이너에 없다).
    [[nodiscard]] Unit::SPtr Find(const Common::UnitId unitId) const;
    [[nodiscard]] size_t Size() const noexcept { return _cellOfUnit.size(); }

private:
    struct Cell
    {
        int32_t column{};
        int32_t row{};

        [[nodiscard]] constexpr bool operator==(const Cell&) const noexcept = default;

        // 칸 거리. 0 이면 같은 칸, 1 이면 둘레 3x3, 2 면 둘레 5x5 테두리. 시야 단계의 정의 그 자체다.
        [[nodiscard]] constexpr int32_t DistanceTo(const Cell& other) const noexcept
        {
            return std::max(std::abs(column - other.column), std::abs(row - other.row));
        }
    };

    // 존 밖 좌표는 가장 가까운 칸으로 붙인다(경계를 막 넘어 존 이동을 기다리는 동안에도 격자에 남는다).
    [[nodiscard]] Cell CellOf(const float x, const float y) const noexcept;

    // 칸 배열을 [행, 열]로 본다.
    [[nodiscard]] auto Cells() noexcept { return std::mdspan(_cells.data(), _rows, _columns); }
    [[nodiscard]] auto Cells() const noexcept { return std::mdspan(_cells.data(), _rows, _columns); }

    // center 에서 칸 거리 radius 이하의 칸 중 격자 안의 것들. skip 에서도 거리 radius 이하인 칸은 뺀다
    // (차집합 -- 칸 이동의 lost/gained).
    template <typename TFunc>
    void ForEachCellAround(const Cell center, const int32_t radius, const std::optional<Cell> skip, TFunc&& func) const;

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
void AoiGrid::ForEachCellAround(const Cell center, const int32_t radius, const std::optional<Cell> skip, TFunc&& func) const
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
    const auto found = _cellOfUnit.find(unitId);
    if (found == _cellOfUnit.end())
    {
        return;
    }
    const auto center = found->second;
    ForEachCellAround(center, kViewRadius, std::nullopt, [&](const Cell cell)
    {
        const auto range = center.DistanceTo(cell) <= kNearRadius ? ERange::Near : ERange::Far;
        for (const auto& unit : Cells()[cell.row, cell.column])
        {
            func(static_cast<const Unit&>(*unit), range);
        }
    });
}
