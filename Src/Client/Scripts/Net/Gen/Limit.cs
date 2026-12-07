// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/limit.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class Packets
{
    /// <summary>
    /// 클라이언트가 보내는 프레임 본문 상한(64KB). Gateway 가 클라이언트에게서 받을 때(gateway.cfg packet.max_client_body_bytes),
    /// 클라이언트·봇이 보내기 전에(GameLink.Send) 본다. 클라이언트가 보내는 패킷(C2Z·C2W 대역)은 CodeGen 이 상한대로 채운 본문이
    /// 이 값 - 봉투 18 안에 드는지 검사한다. 설정은 이 값보다 작게 잡을 수 없다(설정 최소 = 이 값, CodeGen 이 검사한 패킷이 늘 통과하게).
    /// </summary>
    public const int MaxClientSendBodyBytes = 65536;

    /// <summary>
    /// 그 밖의 모든 프레임 본문 상한(1MB): 서버끼리 양방향, Gateway 가 클라이언트로 보내는 것, 클라이언트가 받는 것.
    /// 서버 설정은 packet.max_body_bytes(gateway·world·zone.cfg, 최소 = 이 값)이고 CodeGen 은 클라이언트가 보내지 않는 패킷을
    /// 이 값 - 봉투 18 로 검사한다. 서버 콘텐츠의 바이트 예산(입장 우편 자르기 등)도 설정값이 아니라 이 값을 쓴다 -- 설정은 올릴 수만 있어
    /// 이 값 안에 든 본문은 어느 설정에서도 받는 쪽이 끊지 않는다.
    /// </summary>
    public const int MaxFrameBodyBytes = 1048576;

    /// <summary>
    /// 채팅 한 줄(UTF-8 바이트). 한글은 글자당 3바이트라 약 85자다.
    /// 콘텐츠가 상한 없이 이어 붙이면 프레임 본문 상한을 넘어 그 링크가 끊기므로 Zone/World/클라이언트가 함께 지킨다(이유는 ContentLimit.h 머리말).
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
