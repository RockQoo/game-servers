#include "pch.h"
#include "Unit/Unit.h"

#include "Loot/LootComponent.h"
#include "Monster/MonsterAiComponent.h"
#include "Zone/Zone.h"

// 컴포넌트는 칸마다 하나씩이다(SlotArray::Find 의 static_cast 가 기대는 전제). 컴포넌트를 늘리면 여기에도 한 줄.
static_assert(
    IsEachSlotCoveredOnce<EUnitComponent, MoveComponent, CombatComponent, MonsterAiComponent, LootComponent>());

Unit::Unit(const Common::UnitId unitId, const EType type, const Common::ZoneId zoneId, const float x, const float y)
    : _unitId(unitId)
    , _type(type)
    , _zoneId(zoneId)
{
    // 모든 유닛이 자리를 가지므로 이동 칸만 여기서, 나머지는 파생이 채운다.
    AddComponent<MoveComponent>(x, y, _moveMarks);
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
    // 잠금 한 번
    const auto view = combat != nullptr ? (*combat)->GetAppearView() : CombatComponent::AppearView{};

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
