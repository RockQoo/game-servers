// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/task.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

// ETaskType(Schema 열거형)의 값. 손 코드 쪽 partial 클래스가 본문 해석 함수를 가진다.
public static partial class TaskKinds
{
    /// <summary>우편 추가(Mail, Added)</summary>
    public const ushort MailAdd = 0x0101;

    /// <summary>우편 삭제(Mail, Removed)</summary>
    public const ushort MailDel = 0x0102;

    /// <summary>재화 갱신(Currency, Updated)</summary>
    public const ushort CurrencyUpdate = 0x0201;

    /// <summary>새 묶음(Item, Added) -- itemId 는 묶음이 처음 생길 때만 발급한다</summary>
    public const ushort ItemAdd = 0x0301;

    /// <summary>묶음 개수 변경(Item, CountChanged)</summary>
    public const ushort ItemCount = 0x0302;

    /// <summary>레벨·경험치 갱신(Level, Updated)</summary>
    public const ushort LevelUpdate = 0x0401;
}
