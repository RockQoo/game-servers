#include "pch.h"
#include "Data/GameData.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

// 정렬하지 않고 1 부터 하나씩인지 막는다: 사람이 표를 위에서 아래로 레벨 순으로 읽고, GetAll 이 1 부터 빈 칸 없어야 한다.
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
        if (row.level == 1 && (row.hpPct != LevelSpec::kHundredPercent || row.attackPct != LevelSpec::kHundredPercent))
        {
            Fail(std::format("{} 레벨 1 의 hp_pct·attack_pct 는 100 이어야 한다(직업 수치 그대로 시작): {}·{}",
                             Where(at, "hp_pct"), row.hpPct, row.attackPct));
        }
        // 앞 줄이 0(최대)인데 뒷줄이 또 있으면 그 줄에는 닿지 못한다.
        if (!_specs.empty() && _specs.back().IsMax())
        {
            Fail(std::format("{} 레벨 {} 의 exp_to_next 가 0(최대 레벨)인데 뒤에 줄이 더 있다", Where(at, "level"),
                             _specs.back().level));
        }
        _specs.push_back(LevelSpec{.level = row.level, .expToNext = row.expToNext, .hpPct = row.hpPct,
                                   .attackPct = row.attackPct, .mpPct = row.mpPct});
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
