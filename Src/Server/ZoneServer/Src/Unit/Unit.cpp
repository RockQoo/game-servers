#include "pch.h"
#include "Unit/Unit.h"

#include "Zone/Zone.h"

Unit::Unit(const Common::UnitId unitId, const EType type, const Common::ZoneId zoneId, const float x, const float y)
    : _unitId(unitId)
    , _type(type)
    , _zoneId(zoneId)
{
    // 모든 유닛이 자리를 가지므로 이동 칸만 여기서, 나머지는 파생이 채운다.
    AddComponent<MoveComponent>(x, y);
}

Common::Position Unit::GetPosition() const
{
    return Get<MoveComponent>()->GetPosition();
}

bool Unit::IsDead() const
{
    const auto* combat = Find<CombatComponent>();
    return combat != nullptr && (*combat)->IsDead();
}

Common::UnitAppearInfo Unit::Describe() const
{
    static_assert(std::to_underlying(EType::Player) == std::to_underlying(Common::EUnitKind::Player)
                  && std::to_underlying(EType::Monster) == std::to_underlying(Common::EUnitKind::Monster)
                  && std::to_underlying(EType::Loot) == std::to_underlying(Common::EUnitKind::Loot));

    const auto* combat = Find<CombatComponent>();
    const auto view = combat != nullptr ? (*combat)->GetAppearView() : CombatComponent::AppearView{};   // 잠금 한 번

    return Common::UnitAppearInfo{_unitId, static_cast<Common::EUnitKind>(std::to_underlying(_type)), GetVariant(),
                                  GetPosition(), view.hp.hp, view.hp.maxHp, view.level};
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

ClientRoute Unit::GetClientRoute() const noexcept
{
    return ClientRoute{};
}

Core::SessionHolder* Unit::GetWorldLink() const noexcept
{
    return nullptr;
}
