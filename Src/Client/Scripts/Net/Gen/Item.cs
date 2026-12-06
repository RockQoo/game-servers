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
/// 아이템 종류. 지금은 몬스터가 떨어뜨리는 재료뿐이고 전부 겹쳐 쌓인다(스택형).
/// 0 은 재화와 같은 이유로 "종류 없음" 예약값이다 -- 룻의 모양(variant) 0 은 골드를 뜻한다.
/// </summary>
public enum ItemType : ushort
{
    None = 0,
    /// <summary>어느 몬스터가 무엇을 떨어뜨리는지는 Shared/Data/monsters.csv 의 drop_item 열</summary>
    Feather = 1,
    Fur = 2,
    Claw = 3,
}
