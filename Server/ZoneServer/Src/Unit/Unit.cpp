#include "pch.h"
#include "Unit/Unit.h"

#include "Zone/Zone.h"

Unit::Unit(const Common::UnitId unitId, const EType type, const Common::ZoneId zoneId,
           const float x, const float y, const int32_t maxHp)
    : _unitId(unitId)
    , _type(type)
    , _zoneId(zoneId)
    , _combat(maxHp)
{
    // 모든 유닛은 자리를 가지므로 이동 칸은 여기서 채운다. 나머지 칸은 종류마다 파생이 채운다.
    AddComponent<MoveComponent>(x, y);
}

Common::Position Unit::GetPosition() const
{
    const auto move = Get<MoveComponent>().RLock();
    return Common::Position{move->GetX(), move->GetY()};
}

Common::UnitAppearInfo Unit::Describe() const
{
    static_assert(std::to_underlying(EType::Player) == std::to_underlying(Common::EUnitKind::Player)
                  && std::to_underlying(EType::Monster) == std::to_underlying(Common::EUnitKind::Monster));

    return Common::UnitAppearInfo{_unitId, static_cast<Common::EUnitKind>(std::to_underlying(_type)),
                                  GetPosition(), _combat.GetHp(), _combat.GetMaxHp()};
}

void Unit::OnAttacked(const Common::UnitId /*attackerId*/) noexcept
{
}

void Unit::Tick(const UnitTickContext& context)
{
    for (const auto& slot : _components)
    {
        if (slot != nullptr && slot->GetTickMode() != ETickMode::None)
        {
            slot->Tick(*this, context);
        }
    }
}

void Unit::RollbackUoW(const ZoneUnitOfWork& /*unitOfWork*/) noexcept
{
}

Core::SessionId Unit::GetClientSessionId() const noexcept
{
    return Core::SessionId{};
}

Core::SessionHolder* Unit::GetWorldLink() const noexcept
{
    return nullptr;
}
