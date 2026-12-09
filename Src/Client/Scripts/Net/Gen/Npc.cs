// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/npc.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

/// <summary>
/// NPC 가 하는 일(npcs.csv 의 role 열). 서버는 상점(Shop)만 본다(거리 검사). 마을 사람(Villager)은 클라이언트만 그린다 --
/// 제자리 둘레를 걷는 연출이고 서버 유닛이 아니다(시야·틱·출현 통지를 타지 않는다).
/// </summary>
public enum NpcRole : byte
{
    None = 0,
    /// <summary>상점 주인. 클릭하면 상점 창(C2ZNpcShopBuy 는 이 NPC 와 같은 존·거리 안에서만)</summary>
    Shop = 1,
    /// <summary>마을 사람(클라이언트 연출만, 둘레 wander 반지름 안을 걷는다)</summary>
    Villager = 2,
}

/// <summary>NPC·상점 상수.</summary>
public static partial class Npc
{
    /// <summary>
    /// 상점 NPC 와 이만큼 안에 있어야 산다(서버 판정). 클라이언트는 NPC 를 누르면 이 안까지 걸어간 뒤 창을 연다.
    /// 이동 확정이 틱 끝이라 클라이언트가 본 내 위치와 서버 위치가 조금 다를 수 있어 줍기(3)보다 넉넉하다.
    /// </summary>
    public const float ShopRange = 8.0f;

    /// <summary>한 번에 살 수 있는 개수 상한(1~이 값). 값 x 개수가 넘치지 않게 하는 상한이기도 하다</summary>
    public const int MaxShopBuyCount = 99;
}
