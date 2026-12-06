#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

// levels.csv 의 사람 코드. 형식·범위·레벨 겹침은 생성된 LevelTable::Load.

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

// 표 안: level 은 1 부터 하나씩(정렬하지 않는다 -- 표를 읽는 사람이 위에서 아래로 레벨을 본다), 레벨 1 은 hp_pct·attack_pct 100,
// exp_to_next 0(최대)은 마지막 줄만. 행으로 LevelSpec 을 만든다(줄 순서 = 레벨 순서라 GetAll 은 1 부터 빈 칸 없이).
void LevelTable::OnLoaded(const Core::CsvFile& file)
{
    _specs.reserve(_rows.size());
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        if (const auto expected = at + 1; row.level != expected)
        {
            Fail(std::format("{} 레벨은 1 부터 빈 칸 없이 하나씩이다: {} 자리에 {}", Where(at, "level"), expected, row.level));
        }
        if (row.level == 1 && (row.hpPct != 100 || row.attackPct != 100))
        {
            Fail(std::format("{} 레벨 1 의 hp_pct·attack_pct 는 100 이어야 한다(직업 수치 그대로 시작): {}·{}", Where(at, "hp_pct"), row.hpPct,
                             row.attackPct));
        }
        // 앞 줄이 0(최대)인데 뒷줄이 또 있으면 그 줄에는 닿지 못한다.
        if (!_specs.empty() && _specs.back().IsMax())
        {
            Fail(std::format("{} 레벨 {} 의 exp_to_next 가 0(최대 레벨)인데 뒤에 줄이 더 있다", Where(at, "level"), _specs.back().level));
        }
        _specs.push_back(LevelSpec{.level = row.level, .expToNext = row.expToNext, .hpPct = row.hpPct, .attackPct = row.attackPct});
    }

    if (_specs.empty())
    {
        Fail(std::format("{} 에 레벨이 하나도 없다", file.Name()));
    }
    if (!_specs.back().IsMax())
    {
        Fail(std::format("{} 마지막 줄(레벨 {})의 exp_to_next 는 0(최대 레벨)이어야 한다: {}", file.Name(), _specs.back().level,
                         _specs.back().expToNext));
    }
}
