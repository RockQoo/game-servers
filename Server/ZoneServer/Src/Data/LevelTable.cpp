#include "pch.h"
#include "Data/LevelTable.h"

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Base/CsvFile.h"

namespace
{
    [[noreturn]] void Fail(std::string message)
    {
        throw Core::CoreException(Core::ECoreErrorCode::InvalidArgument, std::move(message));
    }
}

void LevelTable::Load(const Core::CsvFile& file)
{
    // 줄 순서대로 읽되, level 이 1 부터 하나씩 늘어야 한다(정렬하지 않는다 -- 표를 읽는 사람이 위에서 아래로 레벨을 본다).
    for (const auto& row : file.Rows())
    {
        const LevelSpec spec{
            .level = static_cast<uint8_t>(row.Int("level", 1, 255)),
            .expToNext = static_cast<int32_t>(row.Int("exp_to_next", 0, 100'000'000)),
            .hpPct = static_cast<int32_t>(row.Int("hp_pct", 1, 10'000)),
            .attackPct = static_cast<int32_t>(row.Int("attack_pct", 1, 10'000)),
        };
        if (Find(spec.level))
        {
            Fail(std::format("{} 레벨 {} 이 겹친다", row.Where("level"), spec.level));
        }
        if (const auto expected = _levels.size() + 1; spec.level != expected)
        {
            Fail(std::format("{} 레벨은 1 부터 빈 칸 없이 하나씩이다: {} 자리에 {}", row.Where("level"), expected, spec.level));
        }
        if (spec.level == 1 && (spec.hpPct != 100 || spec.attackPct != 100))
        {
            Fail(std::format("{} 레벨 1 의 hp_pct·attack_pct 는 100 이어야 한다(직업 수치 그대로 시작): {}·{}",
                             row.Where("hp_pct"), spec.hpPct, spec.attackPct));
        }
        // 앞 줄이 0(최대)인데 뒷줄이 또 있으면 그 줄에는 닿지 못한다.
        if (!_levels.empty() && _levels.back().IsMax())
        {
            Fail(std::format("{} 레벨 {} 의 exp_to_next 가 0(최대 레벨)인데 뒤에 줄이 더 있다", row.Where("level"), _levels.back().level));
        }
        _levels.push_back(spec);
    }

    if (_levels.empty())
    {
        Fail(std::format("{} 에 레벨이 하나도 없다", file.Name()));
    }
    if (!_levels.back().IsMax())
    {
        Fail(std::format("{} 마지막 줄(레벨 {})의 exp_to_next 는 0(최대 레벨)이어야 한다: {}", file.Name(), _levels.back().level,
                         _levels.back().expToNext));
    }
}

const LevelSpec* LevelTable::Find(const uint8_t level) const noexcept
{
    return level >= 1 && level <= _levels.size() ? &_levels[level - 1] : nullptr;
}
