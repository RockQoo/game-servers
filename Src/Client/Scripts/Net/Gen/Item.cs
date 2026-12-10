// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/item.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// 재화 종류. Zone 이 판정하고 World 가 DB 에 반영하고 클라이언트가 화면에 표시하는, 세 쪽이 공유하는 계약이다.
/// 0 은 "종류 없음/미지정" 예약값이다 -- 기본값으로 초기화된 값이 실수로 골드를 가리키는 것보다, 알 수 없는 종류로 즉시
/// 거부되는 게 낫다(zoneId 를 1부터 세는 것과 같은 판단).
/// </summary>
public enum CurrencyType : byte
{
    None = 0,
    Gold = 1,
}

/// <summary>
/// 아이템 분류(Shared/Data/items.csv 의 item_type 열). 아이템 하나하나는 enum 이 아니라 items.csv 의 줄이고(id = 아이템 번호,
/// ItemInfo::templateId), 코드는 분류로만 가른다(물약만 먹을 수 있다 등). 0 은 재화와 같은 이유로 "분류 없음" 예약값이다.
/// </summary>
public enum ItemType : byte
{
    None = 0,
    /// <summary>몬스터가 떨어뜨리는 재료(깃털·털가죽·발톱). 상점에 팔 수만 있다</summary>
    Material = 1,
    /// <summary>먹으면 HP·MP 가 찬다(items.csv 의 hp·mp 열, C2ZItemUse)</summary>
    Potion = 2,
}
