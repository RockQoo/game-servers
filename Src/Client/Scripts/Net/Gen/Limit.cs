// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/limit.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class Packets
{
    /// <summary>
    /// 채팅 한 줄(UTF-8 바이트). 한글은 글자당 3바이트라 약 85자다.
    /// 프레임 본문 상한(8192)을 넘으면 그 링크가 끊기므로 Zone/World/클라이언트가 함께 지킨다(이유는 ContentLimit.h 머리말).
    /// </summary>
    public const int MaxChatBytes = 256;
}

/// <summary>서버 Common 의 콘텐츠 상한(ContentLimit.h) 중 클라이언트도 쓰는 것.</summary>
public static partial class ContentLimit
{
    /// <summary>
    /// 가방 칸 수(묶음 수). 묶음이 가득 차면(zone.cfg bag.max_stack) 같은 종류라도 새 묶음(새 itemId)을 만든다.
    /// 아이템 한 개는 W2ZEnterZone 에 14바이트(id 8 + 종류 2 + 개수 4)라 칸이 다 차도 300바이트 남짓이다.
    /// </summary>
    public const int MaxBagSlots = 20;
}
