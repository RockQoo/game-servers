#include "pch.h"
#include "Player/LevelModel.h"
#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Task/UnitOfWork.h"

const LevelSpec& LevelModel::SpecOf(const uint8_t level) const noexcept
{
    if (_levelSpecs.empty())
    {
        return kFlatLevelSpec;
    }
    const size_t index = std::clamp<size_t>(level, 1, _levelSpecs.size()) - 1;
    return _levelSpecs[index];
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

    // int64 로 센다: 모은 양 + 이번 양이 int32 를 넘을 수 있다(지금 표·몬스터 상한으론 안 넘지만 계약으로 막지 않는다).
    auto level = _info.level;
    int64_t exp = static_cast<int64_t>(_info.exp) + amount;
    int32_t gained = 0;
    while (true)
    {
        const auto& spec = SpecOf(level);
        if (spec.IsMax())
        {
            exp = 0;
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
        return;
    }

    // 기록을 먼저 하고 대입한다: 기록(할당)이 던져도 값이 그대로라 되돌릴 것이 없다(지갑·가방은 대입이 먼저라 이 빈틈이 있다).
    const auto prev = _info;
    unitOfWork.AddTask<Common::LevelUpdateTask>(value, prev);
    _info = value;
}
