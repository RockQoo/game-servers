using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace GameClient.Net;

/// <summary>
/// 상점·NPC 계산(Docs/npc-shop.html). 판정은 서버가 한다: 여기 값은 화면에 보여 주고 거절될 요청을 미리 거르는 데만 쓴다.
/// 클라이언트는 상점 품목을 서버에 묻지 않고 같은 csv(npc_shop_items.csv·items.csv)를 읽는다. Godot 을 모르는 코드라 테스트·봇이 같이 쓴다.
/// </summary>
public static class Shop
{
    /// <summary>그 NPC 가 파는 아이템(npc_shop_items.csv 줄 순서).</summary>
    public static IReadOnlyList<ItemRow> ItemsOf(GameData data, UInt16 npcId) =>
        [.. data.NpcShopTable.All.Where(row => row.NpcId == npcId)
            .Select(row => data.ItemTable.Find(row.ItemId))
            .OfType<ItemRow>()];

    /// <summary>npcs.csv 좌표는 존 왼쪽 아래 기준이다(서버 PlayerShop 과 같은 셈).</summary>
    public static (float X, float Y) PositionOf(NpcRow npc) =>
        (ZoneLayout.MinXOf(npc.Zone) + npc.X, ZoneLayout.MinYOf(npc.Zone) + npc.Y);

    /// <summary>서버는 거리 &lt;= ShopRange 를 받는다. 이동 확정이 틱 끝이라 조금 안쪽에서만 보낸다.</summary>
    public static bool IsInRange(NpcRow npc, float x, float y, float margin = 1f)
    {
        var (nx, ny) = PositionOf(npc);
        var reach = Npc.ShopRange - margin;
        return ((nx - x) * (nx - x)) + ((ny - y) * (ny - y)) <= reach * reach;
    }

    /// <summary>사기 개수 상한: 서버 상한과 남은 골드로 살 수 있는 수 중 작은 쪽(0 이면 못 산다).</summary>
    public static Int32 MaxBuyCount(ItemRow item, Int64 gold) =>
        item.BuyPrice <= 0 ? 0 : (Int32)Math.Clamp(gold / item.BuyPrice, 0, Npc.MaxShopBuyCount);

    public static bool IsPotion(ItemRow item) => item.ItemType == ItemType.Potion;

    /// <summary>물약 단축키(5 = HP, 6 = MP)가 고르는 종류: 그 자원을 채우는 물약 중 번호가 가장 작은 것.</summary>
    public static UInt16? PotionFor(GameData data, bool isMpPotion) =>
        data.ItemTable.All.Where(item => IsPotion(item) && (isMpPotion ? item.Mp > 0 : item.Hp > 0))
            .Select(item => (UInt16?)item.Id).FirstOrDefault();

    /// <summary>
    /// 마을 사람의 다음 걸음 목표: 자리(npcs.csv) 둘레 wander 반지름 안의 점. 같은 NPC·같은 걸음 번호면 모든 클라이언트가 같은 점을 고른다
    /// (서버 유닛이 아니라 화면마다 따로 걷지만 대체로 비슷하게 보이게).
    /// </summary>
    public static (float X, float Y) WanderPoint(NpcRow npc, Int32 step)
    {
        var (cx, cy) = PositionOf(npc);
        if (npc.Wander <= 0)
        {
            return (cx, cy);
        }

        var random = new Random(HashCode.Combine(npc.Id, step) & Int32.MaxValue);
        var angle = random.NextDouble() * Math.PI * 2;
        var radius = npc.Wander * Math.Sqrt(random.NextDouble());
        return (cx + (float)(Math.Cos(angle) * radius), cy + (float)(Math.Sin(angle) * radius));
    }
}

/// <summary>모델 파일 검사는 클라이언트만 한다(Game/GameData.cs 의 Verify).</summary>
public sealed partial class NpcTable
{
    public void CheckModels(Func<string, bool> modelExists)
    {
        for (var index = 0; index < _rows.Count; index++)
        {
            var npc = _rows[index];
            if (!modelExists(npc.Model))
            {
                throw new InvalidDataException(
                    $"{Where(index, "model")} 모델 '{npc.Model}' 이 없다(Src/Client/Assets/Models/{npc.Model}.glb)");
            }
        }
    }
}
