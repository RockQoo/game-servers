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

void ItemTable::OnLoaded(const Core::CsvFile&)
{
    for (const auto [index, row] : std::views::enumerate(_rows))
    {
        const auto at = static_cast<size_t>(index);
        if (row.itemType == EItemType::None)
        {
            Fail(std::format("{} 아이템 분류가 없다(material·potion)", Where(at, "item_type")));
        }
        // 같으면 사서 바로 팔아도 남지 않지만 상점 돈벌이 길이 될 만한 자리를 두지 않는다(같은 값도 막는다).
        if (row.buyPrice > 0 && row.buyPrice <= row.sellPrice)
        {
            Fail(std::format("{} 사는 값 {} 은 파는 값 {} 보다 커야 한다", Where(at, "buy_price"), row.buyPrice, row.sellPrice));
        }
        if (row.itemType == EItemType::Potion && row.hp <= 0 && row.mp <= 0)
        {
            Fail(std::format("{} 물약은 hp·mp 중 하나가 있어야 한다", Where(at, "hp")));
        }
    }
}
