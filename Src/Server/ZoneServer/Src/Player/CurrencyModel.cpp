#include "pch.h"
#include "Player/CurrencyModel.h"
#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Task/UnitOfWork.h"

CurrencyModel::CurrencyModel(const std::vector<Common::CurrencyInfo>& initialCurrencies) noexcept
{
    for (const auto& info : initialCurrencies)
    {
        // 모르는 종류는 버린다: 이 빌드가 모르는 재화가 DB 에 있어도 입장을 막을 이유는 없다.
        if (auto* const field = Field(info.type); field != nullptr)
        {
            *field = info.amount;
        }
    }
}

std::vector<Common::CurrencyInfo> CurrencyModel::Snapshot() const
{
    return {Common::CurrencyInfo{.type = Common::ECurrencyType::Gold, .amount = _gold}};
}

int64_t CurrencyModel::Get(const Common::ECurrencyType type) const noexcept
{
    switch (type)
    {
    case Common::ECurrencyType::Gold:
        return _gold;
    default:
        return 0;
    }
}

EErrorCode CurrencyModel::AddCurrency(const Common::ECurrencyType type, const int64_t amount,
                                      Core::UnitOfWork& unitOfWork)
{
    if (amount < 0)
    {
        // 음수 차감을 막는다: 증가·감소가 섞이면 로그로 의도를 못 가린다.
        return EErrorCode::InvalidCurrencyAmount;
    }

    const auto* const field = Field(type);
    if (!field)
    {
        return EErrorCode::UnknownCurrencyType;
    }

    // 더하기 전에 본다: 넘친 합은 정의되지 않은 동작이라 그 결과(감긴 음수)로 거절에 기대면 안 된다.
    if (amount > std::numeric_limits<int64_t>::max() - *field)
    {
        return EErrorCode::CurrencyOverflow;
    }

    return SetTracked(type, *field + amount, unitOfWork);
}

EErrorCode CurrencyModel::DecCurrency(const Common::ECurrencyType type, const int64_t amount,
                                      Core::UnitOfWork& unitOfWork)
{
    if (amount < 0)
    {
        return EErrorCode::InvalidCurrencyAmount;
    }

    const auto* const field = Field(type);
    if (!field)
    {
        return EErrorCode::UnknownCurrencyType;
    }

    return SetTracked(type, *field - amount, unitOfWork);
}

EErrorCode CurrencyModel::SetCurrency(const Common::ECurrencyType type, const int64_t value,
                                      Core::UnitOfWork& unitOfWork)
{
    return SetTracked(type, value, unitOfWork);
}

int64_t* CurrencyModel::Field(const Common::ECurrencyType type) noexcept
{
    switch (type)
    {
    case Common::ECurrencyType::Gold:
        return &_gold;
    default:
        return nullptr;
    }
}

EErrorCode CurrencyModel::SetTracked(const Common::ECurrencyType type, const int64_t newValue,
                                     Core::UnitOfWork& unitOfWork)
{
    auto* const field = Field(type);
    if (!field)
    {
        return EErrorCode::UnknownCurrencyType;
    }

    if (newValue < 0)
    {
        // 0으로 깎지 않는다(부분 적용 금지, CurrencyModel.h 주석).
        return EErrorCode::NotEnoughCurrency;
    }

    const auto oldValue = *field;
    if (newValue == oldValue)
    {
        return EErrorCode::Success;
    }

    *field = newValue;
    unitOfWork.AddTask<Common::CurrencyUpdateTask>(Common::CurrencyInfo{type, newValue},
                                                   Common::CurrencyInfo{type, oldValue});

    return EErrorCode::Success;
}
