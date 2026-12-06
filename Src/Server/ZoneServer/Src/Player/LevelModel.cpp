#include "pch.h"
#include "Player/LevelModel.h"
#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Task/UnitOfWork.h"

const LevelSpec& LevelModel::SpecOf(const uint8_t level) const noexcept
{
    if (_table.empty())
    {
        return kFlatLevelSpec;
    }
    const size_t index = std::clamp<size_t>(level, 1, _table.size()) - 1;
    return _table[index];
}

std::expected<int32_t, EErrorCode> LevelModel::AddExp(const int32_t amount, Core::UnitOfWork& unitOfWork)
{
    if (amount < 0)
    {
        return std::unexpected(EErrorCode::InvalidExpAmount);
    }
    if (amount == 0 || IsMaxLevel())
    {
        return 0;
    }

    // int64 로 센다 -- 이 레벨에서 모은 양 + 이번 양이 int32 를 넘을 수 있다(표 상한 1억 + 몬스터 상한 100만은 넘지 않지만 계약으로 막지 않는다).
    auto level = _info.level;
    int64_t exp = static_cast<int64_t>(_info.exp) + amount;
    int32_t gained = 0;
    while (true)
    {
        const auto& spec = SpecOf(level);
        if (spec.IsMax())
        {
            exp = 0;   // 최대 레벨: 더 모으지 않는다
            break;
        }
        if (exp < spec.expToNext)
        {
            break;
        }
        exp -= spec.expToNext;
        ++level;
        ++gained;
    }

    SetTracked(Common::LevelInfo{.level = level, .exp = static_cast<int32_t>(exp)}, unitOfWork);
    return gained;
}

void LevelModel::SetLevel(const Common::LevelInfo value, Core::UnitOfWork& unitOfWork)
{
    SetTracked(value, unitOfWork);
}

void LevelModel::SetTracked(const Common::LevelInfo value, Core::UnitOfWork& unitOfWork)
{
    if (value == _info)
    {
        return;   // 바뀐 게 없으면 태스크를 남기지 않는다(CurrencyModel::SetTracked 와 같다)
    }

    // 태스크를 먼저 기록하고 대입한다 -- 기록(할당)에서 던지면 값은 그대로라 되돌릴 것이 없다(지갑·가방의 bad_alloc 빈틈을 여기엔 두지 않는다).
    const auto prev = _info;
    unitOfWork.AddTask<Common::LevelUpdateTask>(value, prev);
    _info = value;
}
