#pragma once

#include "Unit/UnitComponent.h"

#include "Server/Common/Gen/Item.h"
#include "Server/Common/Src/ItemInfo.h"

// 한 사람만 줍는다: 줍기(BASIC)와 시간 초과(TICK)가 동시에 올 수 있어 둘 다 이 칸의 쓰기 잠금 안에서 표시하고 먼저 표시한
// 쪽만 이긴다. 줍기는 지갑·가방에 넣기가 성공한 뒤에만 표시하고, 그 작업 단위가 롤백되면 표시를 풀어 룻이 그대로 남는다.
class LootComponent final
{
public:
    static constexpr EUnitComponent kSlot = EUnitComponent::Loot;
    // 사라지는 시각은 LootSpawner 가 센다
    static constexpr ETickMode kTickMode = ETickMode::None;

    LootComponent(const Common::ItemTemplateId templateId, const int32_t amount) noexcept
        : _templateId(templateId)
        , _amount(amount)
    {
    }

    [[nodiscard]] bool IsGold() const noexcept { return _templateId == Common::kNoItem; }
    [[nodiscard]] Common::ItemTemplateId GetTemplateId() const noexcept { return _templateId; }
    [[nodiscard]] int32_t GetAmount() const noexcept { return _amount; }

    [[nodiscard]] bool IsTaken() const noexcept { return _isTaken; }
    void MarkTaken() noexcept { _isTaken = true; }
    void UnmarkTaken() noexcept { _isTaken = false; }

    // 시간 초과용: 확인과 표시가 한 잠금 안이다.
    [[nodiscard]] bool TryMarkTaken() noexcept { return !std::exchange(_isTaken, true); }

private:
    const Common::ItemTemplateId _templateId;
    const int32_t _amount;
    bool _isTaken{};
};
