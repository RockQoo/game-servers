#pragma once

#include "Unit/UnitComponent.h"

#include "Server/Common/Src/CurrencyType.h"

// 바닥에 떨어진 것 하나의 내용과 "주인이 정해졌나". 룻 유닛만 이 칸을 채운다.
//
// **한 사람만 줍는다.** 줍기(그 사람의 BASIC 레인)와 사라짐(존 TICK)이 동시에 올 수 있어서, 둘 다 이 칸의
// 쓰기 잠금 안에서 `IsTaken` 을 보고 `MarkTaken` 을 한다 -- 먼저 표시한 쪽만 이긴다. 줍기는 상대에게 주는 것이
// 성공한 뒤에만 표시하므로, 가방이 차서 실패하면 룻이 그대로 남는다.
class LootComponent final
{
public:
    static constexpr EUnitComponent kSlot = EUnitComponent::Loot;
    static constexpr ETickMode kTickMode = ETickMode::None;   // 사라지는 시각은 LootSpawner 가 센다

    // itemType 이 None 이면 골드 amount, 아니면 그 아이템 amount 개.
    LootComponent(const EItemType itemType, const int32_t amount) noexcept
        : _itemType(itemType)
        , _amount(amount)
    {
    }

    [[nodiscard]] bool IsGold() const noexcept { return _itemType == EItemType::None; }
    [[nodiscard]] EItemType GetItemType() const noexcept { return _itemType; }
    [[nodiscard]] int32_t GetAmount() const noexcept { return _amount; }

    [[nodiscard]] bool IsTaken() const noexcept { return _taken; }
    void MarkTaken() noexcept { _taken = true; }

    // 아직 아무도 표시하지 않았으면 표시하고 true, 이미 표시돼 있으면 false. 확인과 표시가 같은 잠금 안이다(시간 초과).
    [[nodiscard]] bool TryMarkTaken() noexcept { return !std::exchange(_taken, true); }

private:
    const EItemType _itemType;
    const int32_t _amount;
    bool _taken{};
};
