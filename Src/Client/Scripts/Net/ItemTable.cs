using System.IO;

namespace GameClient.Net;

/// <summary>
/// items.csv(생성 <see cref="ItemTable"/>). 표 안 검사는 서버 Data/ItemTable.cpp 와 같은 규칙이다: 사는 값이 있으면 파는 값보다 크고,
/// 물약은 hp·mp 중 하나가 있다. Godot 을 모르는 코드라 StressBot 도 같이 쓴다.
/// </summary>
public sealed partial class ItemTable
{
    private partial void OnLoaded(CsvTable table)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var row = _rows[index];
            if (row.ItemType == ItemType.None)
            {
                throw new InvalidDataException($"{Where(index, "item_type")} 아이템 분류가 없다(material·potion)");
            }
            if (row.BuyPrice > 0 && row.BuyPrice <= row.SellPrice)
            {
                throw new InvalidDataException(
                    $"{Where(index, "buy_price")} 사는 값 {row.BuyPrice} 은 파는 값 {row.SellPrice} 보다 커야 한다");
            }
            if (row.ItemType == ItemType.Potion && row.Hp <= 0 && row.Mp <= 0)
            {
                throw new InvalidDataException($"{Where(index, "hp")} 물약은 hp·mp 중 하나가 있어야 한다");
            }
        }
    }
}
