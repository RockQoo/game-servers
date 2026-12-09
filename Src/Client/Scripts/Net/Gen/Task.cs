// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/task.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

// ETaskType(Schema 열거형)의 값과 종류마다 본문 읽기(payload 구조체 New + Prev). 공통 읽기 TryReadPaired 는 손 코드 쪽 partial 클래스에 있다.
public static partial class TaskKinds
{
    /// <summary>우편 추가(Mail, Added). New = 들어온 우편, Prev = 빈 값</summary>
    public const ushort MailAdd = 0x0101;

    /// <summary>우편 삭제(Mail, Removed). New = 빈 값, Prev = 지워진 우편 전체(되돌리기·클라이언트가 mailId 를 본다)</summary>
    public const ushort MailDel = 0x0102;

    /// <summary>재화 갱신(Currency, Updated). New·Prev = 같은 종류의 새·이전 잔액</summary>
    public const ushort CurrencyUpdate = 0x0201;

    /// <summary>새 묶음(Item, Added) -- itemId 는 묶음이 처음 생길 때만 발급한다. New = 새 묶음 전체, Prev = 빈 값</summary>
    public const ushort ItemAdd = 0x0301;

    /// <summary>묶음 개수 변경(Item, CountChanged). New·Prev = 같은 묶음(itemId·종류)의 새·이전 개수</summary>
    public const ushort ItemCount = 0x0302;

    /// <summary>묶음 삭제(Item, Removed) -- 다 팔거나 다 먹어 개수가 0 이 됐다. New = 빈 값, Prev = 지워진 묶음 전체(되돌리기가 itemId 까지 그대로 되살린다)</summary>
    public const ushort ItemDel = 0x0303;

    /// <summary>레벨·경험치 갱신(Level, Updated). New·Prev = 새·이전 레벨·경험치</summary>
    public const ushort LevelUpdate = 0x0401;

    /// <summary>MailAdd 본문(<see cref="Packets.MailInfo"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadMailAdd(Packets.TaskRecord task, out Packets.MailInfo next, out Packets.MailInfo prev) =>
        TryReadPaired(task, MailAdd, out next, out prev);

    /// <summary>MailDel 본문(<see cref="Packets.MailInfo"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadMailDel(Packets.TaskRecord task, out Packets.MailInfo next, out Packets.MailInfo prev) =>
        TryReadPaired(task, MailDel, out next, out prev);

    /// <summary>CurrencyUpdate 본문(<see cref="Packets.CurrencyInfo"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadCurrencyUpdate(Packets.TaskRecord task, out Packets.CurrencyInfo next, out Packets.CurrencyInfo prev) =>
        TryReadPaired(task, CurrencyUpdate, out next, out prev);

    /// <summary>ItemAdd 본문(<see cref="Packets.ItemStack"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadItemAdd(Packets.TaskRecord task, out Packets.ItemStack next, out Packets.ItemStack prev) =>
        TryReadPaired(task, ItemAdd, out next, out prev);

    /// <summary>ItemCount 본문(<see cref="Packets.ItemStack"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadItemCount(Packets.TaskRecord task, out Packets.ItemStack next, out Packets.ItemStack prev) =>
        TryReadPaired(task, ItemCount, out next, out prev);

    /// <summary>ItemDel 본문(<see cref="Packets.ItemStack"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadItemDel(Packets.TaskRecord task, out Packets.ItemStack next, out Packets.ItemStack prev) =>
        TryReadPaired(task, ItemDel, out next, out prev);

    /// <summary>LevelUpdate 본문(<see cref="Packets.LevelInfo"/> New + Prev)을 읽는다. 종류가 다르거나 바이트가 모자라거나 남으면 false.</summary>
    public static bool TryReadLevelUpdate(Packets.TaskRecord task, out Packets.LevelInfo next, out Packets.LevelInfo prev) =>
        TryReadPaired(task, LevelUpdate, out next, out prev);
}
