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

void NpcShopTable::OnLoaded(const Core::CsvFile&)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        const auto earlierRows = std::span(_rows).first(at);
        if (std::ranges::any_of(earlierRows, [&row](const NpcShopItemRow& other)
        {
            return other.npcId == row.npcId && other.itemId == row.itemId;
        }))
        {
            Fail(std::format("{} NPC {} 가 아이템 {} 을 두 번 판다", Where(at, "item_id"), row.npcId, row.itemId));
        }
    }
}

void NpcShopTable::PostLoad(const GameData& data)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        if (data.Get<NpcRow>(row.npcId)->role != ENpcRole::Shop)
        {
            Fail(std::format("{} NPC {} 는 상점(role shop)이 아니다", Where(at, "npc_id"), row.npcId));
        }
        if (data.Get<ItemRow>(row.itemId)->buyPrice <= 0)
        {
            Fail(std::format("{} 아이템 {} 은 사는 값(buy_price)이 없다", Where(at, "item_id"), row.itemId));
        }
    }
}
