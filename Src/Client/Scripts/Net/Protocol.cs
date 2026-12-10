using System.Buffers.Binary;
using System.Text;

namespace GameClient.Net;

// 열거형·상수·패킷과 그 구조체는 서버와 같은 원본 Shared/Schema/*.yml 에서 생성된다(Gen/*.cs, 손으로 고치지 않는다: yml → Scripts/codegen.ps1 → 구현).
// 여기는 생성 코드가 쓰는 읽기·쓰기 틀과 화면·봇이 부르는 얇은 함수만 둔다.

public interface IPacketData<TSelf> where TSelf : struct, IPacketData<TSelf>
{
    /// <summary>문자열은 UTF-8 바이트 수로 센다. 쓰기 전에 버퍼를 한 번에 잡으려고 쓴다.</summary>
    int GetWireSize();

    void Write(ref PacketWriter writer);

    static abstract TSelf Read(ref PacketReader reader);
}

/// <summary>
/// 서버 <c>Core::ByteWriter</c>와 같은 형식이다(<c>Core/Src/Packet/ByteTraits.h</c>). 전제: 버퍼는 <see cref="IPacketData{TSelf}.GetWireSize"/>로 미리 잡는다.
/// </summary>
public ref struct PacketWriter
{
    private readonly Span<byte> buffer_;
    private int offset_;

    public PacketWriter(Span<byte> buffer)
    {
        buffer_ = buffer;
        offset_ = 0;
    }

    public readonly int Written => offset_;

    public void WriteByte(byte value) => buffer_[offset_++] = value;

    public void WriteSByte(sbyte value) => buffer_[offset_++] = (byte)value;

    public void WriteBool(bool value) => buffer_[offset_++] = value ? (byte)1 : (byte)0;

    public void WriteInt16(short value)
    {
        BinaryPrimitives.WriteInt16LittleEndian(buffer_[offset_..], value);
        offset_ += 2;
    }

    public void WriteUInt16(ushort value)
    {
        BinaryPrimitives.WriteUInt16LittleEndian(buffer_[offset_..], value);
        offset_ += 2;
    }

    public void WriteInt32(int value)
    {
        BinaryPrimitives.WriteInt32LittleEndian(buffer_[offset_..], value);
        offset_ += 4;
    }

    public void WriteUInt32(uint value)
    {
        BinaryPrimitives.WriteUInt32LittleEndian(buffer_[offset_..], value);
        offset_ += 4;
    }

    public void WriteInt64(long value)
    {
        BinaryPrimitives.WriteInt64LittleEndian(buffer_[offset_..], value);
        offset_ += 8;
    }

    public void WriteUInt64(ulong value)
    {
        BinaryPrimitives.WriteUInt64LittleEndian(buffer_[offset_..], value);
        offset_ += 8;
    }

    public void WriteSingle(float value)
    {
        BinaryPrimitives.WriteSingleLittleEndian(buffer_[offset_..], value);
        offset_ += 4;
    }

    /// <summary>uint16 을 넘으면 보내는 코드의 잘못이라 던진다(서버는 빈 본문을 보내 받는 쪽에서 걸리게 한다).</summary>
    public void WriteCount(int count)
    {
        if ((uint)count > ushort.MaxValue)
        {
            throw new InvalidOperationException($"개수·길이 {count} 가 uint16 상한을 넘는다");
        }

        WriteUInt16((ushort)count);
    }

    /// <summary>null(기본값 record struct)은 빈 문자열.</summary>
    public void WriteString(string? text)
    {
        text ??= string.Empty;
        var length = Encoding.UTF8.GetByteCount(text);
        WriteCount(length);
        Encoding.UTF8.GetBytes(text, buffer_[offset_..]);
        offset_ += length;
    }

    /// <summary>null 은 빈 것.</summary>
    public void WriteBytes(byte[]? data)
    {
        data ??= [];
        WriteCount(data.Length);
        data.CopyTo(buffer_[offset_..]);
        offset_ += data.Length;
    }

    public static int SizeOf(string? text) => 2 + Encoding.UTF8.GetByteCount(text ?? string.Empty);

    public static int SizeOf<T>(T[]? items) where T : struct, IPacketData<T>
    {
        var size = 2;
        foreach (var item in items ?? Array.Empty<T>())
        {
            size += item.GetWireSize();
        }

        return size;
    }

    public static int SizeOf(string[]? items)
    {
        var size = 2;
        foreach (var item in items ?? Array.Empty<string>())
        {
            size += SizeOf(item);
        }

        return size;
    }
}

/// <summary>
/// 신뢰할 수 없는 바이트라 예외 대신 <see cref="Ok"/>가 false 가 되고 그 뒤 읽기는 기본값을 돌려준다(서버 <c>Core::ByteReader</c>와 같다).
/// 형식만 본다. 남은 바이트보다 큰 개수는 실패(거짓 개수로 큰 할당을 일으키지 않게), 더 길게 온 것은 통과한다(뒤에 붙은 새 필드).
/// </summary>
public ref struct PacketReader
{
    private readonly ReadOnlySpan<byte> body_;
    private int offset_;
    private bool ok_;

    public PacketReader(ReadOnlySpan<byte> body)
    {
        body_ = body;
        offset_ = 0;
        ok_ = true;
    }

    public readonly bool Ok => ok_;

    /// <summary>다 읽었는데 남으면 쓴 쪽과 모양이 다르다(태스크 본문 읽기가 본다).</summary>
    public readonly int Remaining => body_.Length - offset_;

    private ReadOnlySpan<byte> Take(int size)
    {
        if (!ok_ || body_.Length - offset_ < size)
        {
            ok_ = false;
            return default;
        }

        var span = body_.Slice(offset_, size);
        offset_ += size;
        return span;
    }

    public byte ReadByte() => Take(1) is { IsEmpty: false } span ? span[0] : (byte)0;

    public sbyte ReadSByte() => (sbyte)ReadByte();

    public bool ReadBool() => ReadByte() != 0;

    public short ReadInt16() => Take(2) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt16LittleEndian(span) : (short)0;

    public ushort ReadUInt16() => Take(2) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt16LittleEndian(span) : (ushort)0;

    public int ReadInt32() => Take(4) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt32LittleEndian(span) : 0;

    public uint ReadUInt32() => Take(4) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt32LittleEndian(span) : 0;

    public long ReadInt64() => Take(8) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt64LittleEndian(span) : 0;

    public ulong ReadUInt64() => Take(8) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt64LittleEndian(span) : 0;

    public float ReadSingle() => Take(4) is { IsEmpty: false } span ? BinaryPrimitives.ReadSingleLittleEndian(span) : 0f;

    /// <summary>남은 바이트보다 크면 실패하고 0: 원소마다 1바이트 이상이라 그보다 많을 수 없다(서버 ReadCount 와 같다).</summary>
    public int ReadCount()
    {
        var count = ReadUInt16();
        if (count > body_.Length - offset_)
        {
            ok_ = false;
            return 0;
        }

        return count;
    }

    /// <summary>바이트를 검사하지 않고 그대로 푼다(잘못된 UTF-8 은 대체 문자).</summary>
    public string ReadString()
    {
        var length = ReadCount();
        var span = Take(length);
        return ok_ ? Encoding.UTF8.GetString(span) : string.Empty;
    }

    public byte[] ReadBytes()
    {
        var length = ReadCount();
        var span = Take(length);
        return ok_ ? span.ToArray() : [];
    }
}

/// <summary>읽기는 신뢰할 수 없는 바이트라 예외 대신 <c>false</c>를 돌려준다(그 패킷 하나만 버린다).</summary>
public static partial class Packets
{
    /// <summary>서버 <c>Core::PacketHeader</c>: bodySize(4) + id(2).</summary>
    public const int HeaderSize = 6;

    public static byte[] ToBytes<T>(in T value) where T : struct, IPacketData<T>
    {
        var body = new byte[value.GetWireSize()];
        var writer = new PacketWriter(body);
        value.Write(ref writer);
        if (writer.Written != body.Length)
        {
            throw new InvalidOperationException($"{typeof(T).Name}: 잰 크기 {body.Length} 와 쓴 크기 {writer.Written} 가 다르다");
        }

        return body;
    }

    /// <summary>실패하면 false 와 기본값.</summary>
    public static bool TryRead<T>(ReadOnlySpan<byte> body, out T value) where T : struct, IPacketData<T>
    {
        var reader = new PacketReader(body);
        value = T.Read(ref reader);
        if (!reader.Ok)
        {
            value = default;
        }

        return reader.Ok;
    }

    /// <summary>
    /// 직업은 없는 이름을 새로 만들 때만 쓴다(있는 계정은 그 계정의 직업).
    /// <see cref="CharacterClass.None"/>이면 서버가 만들지 않고 <see cref="ErrorText.ClassRequired"/>로 고르라고 답한다.
    /// </summary>
    public static byte[] Login(string name, string password, CharacterClass characterClass = CharacterClass.None) =>
        new C2WLogin(name, password, characterClass).ToBytes();

    public static byte[] Move(float x, float y) => new C2ZMove(new Position(x, y)).ToBytes();

    /// <summary>대상 없는 기술(자기 둘레 원)은 대상 0.</summary>
    public static byte[] Attack(long target, byte skill) => new C2ZAttack(target, skill).ToBytes();

    /// <summary>서버 상한을 넘으면 글자 단위로 잘라 깨진 UTF-8을 보내지 않는다.</summary>
    public static byte[] Chat(string text)
    {
        while (Encoding.UTF8.GetByteCount(text) > MaxChatBytes)
        {
            text = text[..^1];
        }

        return new C2ZChat(text).ToBytes();
    }

    /// <summary>서버는 data 를 그대로 돌려준다(뜻은 클라이언트가 정한다). 보낸 시각을 실어 왕복 시간을 잰다.</summary>
    public static byte[] Echo(long sentTicks)
    {
        var data = new byte[8];
        BinaryPrimitives.WriteInt64LittleEndian(data, sentTicks);
        return new C2ZEcho(data).ToBytes();
    }

    /// <summary>나에게 우편 한 통(서버 우편 테스트용 요청).</summary>
    public static byte[] MailAdd(string title, string text, long durationSec) => new C2ZMailAdd(title, text, durationSec).ToBytes();

    public static byte[] MailDel(long mailId) => new C2ZMailDel(mailId).ToBytes();

    /// <summary>결과는 Z2CTaskResult로 온다.</summary>
    public static byte[] Pickup(long loot) => new C2ZPickup(loot).ToBytes();

    public readonly partial record struct LevelInfo
    {
        /// <summary>서버 <c>Common::kStartLevel</c>.</summary>
        public static readonly LevelInfo Start = new(1, 0);
    }

    /// <summary>존에 들어갈 때마다 오므로 받으면 통째로 덮는다. totalMails 는 존이 자르기 전 수.</summary>
    public static bool TryReadPlayerSnapshot(ReadOnlySpan<byte> body, out LevelInfo level, out long gold, out List<ItemStack> items,
        out int totalMails, out List<MailInfo> mails)
    {
        var ok = Z2CPlayerSnapshot.TryRead(body, out var snapshot);
        level = snapshot.Level;
        gold = 0;
        foreach (var currency in snapshot.Currencies ?? [])
        {
            if (currency.Type == CurrencyType.Gold)
            {
                gold = currency.Amount;
            }
        }

        items = [.. snapshot.Items ?? []];
        totalMails = snapshot.TotalMails;
        mails = [.. snapshot.Mails ?? []];
        return ok;
    }

    public static bool TryReadLoginResult(ReadOnlySpan<byte> body, out int errorCode, out long playerId, out string name,
        out CharacterClass characterClass) => TryReadLoginResult(body, out errorCode, out playerId, out name, out characterClass, out _);

    public static bool TryReadLoginResult(ReadOnlySpan<byte> body, out int errorCode, out long playerId, out string name,
        out CharacterClass characterClass, out LevelInfo level)
    {
        var ok = W2CLogin.TryRead(body, out var login);
        errorCode = (int)login.ErrorCode;
        playerId = login.PlayerId;
        name = login.PlayerName ?? string.Empty;
        characterClass = login.CharacterClass;
        level = login.Level;
        return ok;
    }

    public static bool TryReadEnterZone(ReadOnlySpan<byte> body, out long playerId, out uint zoneId)
    {
        var ok = Z2CEnterZoneNotify.TryRead(body, out var enter);
        (playerId, zoneId) = (enter.PlayerId, enter.ZoneId);
        return ok;
    }

    /// <summary>
    /// 플레이어의 unitId는 playerId와 같아 내 것인지는 입장 통지의 playerId와 비교한다(내 이동 확인도 여기 섞여 온다).
    /// 좌표가 유한한 수가 아니면 통째로 버린다.
    /// </summary>
    public static bool TryReadMoves(ReadOnlySpan<byte> body, out UnitMove[] moves)
    {
        var ok = Z2CMoveNotify.TryRead(body, out var notify) && notify.Moves.All(move => IsFinite(move.Position));
        moves = ok ? notify.Moves : [];
        return ok;
    }

    /// <summary>좌표가 유한한 수가 아니면 통째로 버린다.</summary>
    public static bool TryReadUnitAppear(ReadOnlySpan<byte> body, out UnitInfo[] units)
    {
        var ok = Z2CUnitAppear.TryRead(body, out var appear) && appear.Units.All(unit => IsFinite(unit.Position));
        units = ok ? appear.Units : [];
        return ok;
    }

    public static bool TryReadUnitDisappear(ReadOnlySpan<byte> body, out long[] unitIds)
    {
        var ok = Z2CUnitDisappear.TryRead(body, out var disappear);
        unitIds = disappear.UnitIds ?? [];
        return ok;
    }

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out byte reason) => TryReadAttackRejected(body, out _, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out long target, out byte reason) =>
        TryReadAttackRejected(body, out target, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out long target, out byte skill, out byte reason)
    {
        var ok = Z2CAttackRejected.TryRead(body, out var rejected);
        (target, skill, reason) = (rejected.Target, rejected.Skill, (byte)rejected.Reason);
        return ok;
    }

    /// <summary>성공이면 서버가 적용한 변경이 그대로 오고, 실패면 오류 코드만 오고 목록은 빈다.</summary>
    public static bool TryReadTaskResult(ReadOnlySpan<byte> body, out int errorCode, out ushort requestPacketId, out TaskRecord[] tasks)
    {
        var ok = Z2CTaskResult.TryRead(body, out var result);
        (errorCode, requestPacketId, tasks) = (result.ErrorCode, result.RequestPacketId, result.Tasks ?? []);
        return ok;
    }

    /// <summary>
    /// 레벨이 오른 사람 둘레(나 포함)에 온다. hp·maxHp 는 오른 뒤 값(살아 있으면 가득, 쓰러져 있으면 hp 0).
    /// 내 경험치·레벨 숫자의 정답은 같은 일의 Z2CTaskResult(<see cref="TaskKinds.LevelUpdate"/>)다.
    /// </summary>
    public static bool TryReadLevelUp(ReadOnlySpan<byte> body, out long unitId, out byte level, out int hp, out int maxHp)
    {
        var ok = Z2CLevelUpNotify.TryRead(body, out var notify);
        (unitId, level, hp, maxHp) = (notify.UnitId, notify.Level, notify.Hp, notify.MaxHp);
        return ok;
    }

    /// <summary>좌표가 유한한 수가 아니면 false.</summary>
    public static bool TryReadRespawn(ReadOnlySpan<byte> body, out long unitId, out float x, out float y, out int hp)
    {
        var ok = Z2CRespawnNotify.TryRead(body, out var notify);
        (unitId, x, y, hp) = (notify.UnitId, notify.Position.X, notify.Position.Y, notify.Hp);
        return ok && IsFinite(notify.Position);
    }

    public static bool TryReadChat(ReadOnlySpan<byte> body, out long sender, out string text)
    {
        var ok = Z2CChatNotify.TryRead(body, out var chat);
        (sender, text) = (chat.SenderPlayerId, chat.Message ?? string.Empty);
        return ok;
    }

    /// <summary><see cref="Echo"/>가 실은 8바이트 시각이 아니면 false.</summary>
    public static bool TryReadEcho(ReadOnlySpan<byte> body, out long sentTicks)
    {
        var ok = Z2CEcho.TryRead(body, out var echo) && echo.Data.Length == 8;
        sentTicks = ok ? BinaryPrimitives.ReadInt64LittleEndian(echo.Data) : 0;
        return ok;
    }

    private static bool IsFinite(Position position) => float.IsFinite(position.X) && float.IsFinite(position.Y);
}

/// <summary>
/// 태스크 본문은 모든 종류가 payload 구조체 New + Prev 한 모양이다(서버 <c>Core::PairedTask</c>, Shared/Schema/task.yml).
/// 종류마다 읽기 함수 <c>TryRead&lt;이름&gt;</c>(Gen/Task.cs)가 <see cref="TryReadPaired{T}"/>를 부른다.
/// </summary>
public static partial class TaskKinds
{
    /// <summary>
    /// 서버 <c>Common::ReadTask</c>와 같은 규칙: 종류가 다르거나, 바이트가 모자라거나, 두 값을 읽고도 남으면 false 와 기본값.
    /// </summary>
    public static bool TryReadPaired<T>(Packets.TaskRecord task, ushort kind, out T next, out T prev) where T : struct, IPacketData<T>
    {
        if (task.Kind != kind)
        {
            (next, prev) = (default, default);
            return false;
        }

        var reader = new PacketReader(task.Payload);
        next = T.Read(ref reader);
        prev = T.Read(ref reader);
        var ok = reader.Ok && reader.Remaining == 0;
        if (!ok)
        {
            (next, prev) = (default, default);
        }

        return ok;
    }
}

public static class ErrorText
{
    /// <summary>실패가 아니다: 없는 이름이라 새로 만들려면 직업을 골라 같은 요청을 다시 보낸다.</summary>
    public const int ClassRequired = (int)ErrorCode.LoginClassRequired;

    public static string Describe(int code) => code switch
    {
        (int)ErrorCode.Success => "성공",
        (int)ErrorCode.InvalidPayload => "본문 파싱 실패",
        (int)ErrorCode.RequestAborted => "서버 처리 중 오류가 나서 되돌렸습니다",
        (int)ErrorCode.TaskWriteFailed => "서버가 결과를 만들지 못해 되돌렸습니다",
        (int)ErrorCode.TaskSendFailed => "서버가 결과를 저장하지 못했습니다. 다시 접속하면 저장된 값으로 맞춰집니다",
        (int)ErrorCode.LoginInvalidInput => "이름과 비밀번호를 확인하세요(비었거나 너무 깁니다)",
        (int)ErrorCode.LoginWrongPassword => "비밀번호가 다릅니다",
        (int)ErrorCode.LoginDbFailure => "서버가 DB에 접근하지 못했습니다",
        (int)ErrorCode.LoginAlreadyAuthenticated => "이미 로그인한 연결입니다",
        (int)ErrorCode.LoginNoZoneAvailable => "입장할 존 서버가 아직 붙지 않았습니다",
        (int)ErrorCode.LoginInProgress => "앞선 로그인을 처리하는 중입니다",
        (int)ErrorCode.LoginPreviousSessionClosing => "같은 계정의 앞선 접속이 아직 나가는 중입니다. 잠시 뒤 다시 시도하세요",
        ClassRequired => "새 캐릭터입니다. 직업을 고르세요",
        (int)ErrorCode.LoginOfflineTokenInvalid => "오프라인 봇 토큰이 틀렸거나 시간이 지났습니다",
        (int)ErrorCode.OfflineNotInZone => "존에 들어간 뒤에 오프라인 모드를 켤 수 있습니다",
        (int)ErrorCode.OfflineBotServerDown => "봇 서버가 붙어 있지 않습니다",
        (int)ErrorCode.OfflineInvalidPath => $"경로가 틀렸습니다(1~{Packets.C2WOfflineStart.MaxWaypoints}개, 월드 안 좌표)",
        (int)ErrorCode.OfflineInvalidSkill => "공격 기술이 틀렸습니다",
        (int)ErrorCode.OfflineAlreadyBot => "이미 봇이 조종하는 접속입니다",
        (int)ErrorCode.OfflineAlreadyStarted => "앞서 시작한 오프라인 모드를 기다리는 중입니다",
        (int)ErrorCode.NotEnoughCurrency => "골드가 모자랍니다",
        (int)ErrorCode.CurrencyOverflow => "골드를 더 가질 수 없습니다",
        (int)ErrorCode.BagFull => "가방이 가득 찼습니다",
        (int)ErrorCode.ItemNotFound => "가방에 없는 아이템입니다",
        (int)ErrorCode.InvalidItemCount => "개수가 맞지 않습니다",
        (int)ErrorCode.ItemNotUsable => "먹을 수 없는 아이템입니다",
        (int)ErrorCode.ItemUserDead => "쓰러진 동안은 먹을 수 없습니다",
        (int)ErrorCode.ItemNotSellable => "상점이 사지 않는 아이템입니다",
        (int)ErrorCode.ItemNoEffect => "이미 가득 차 있습니다",
        (int)ErrorCode.ZoneTransferInProgress => "존을 옮기는 중입니다",
        (int)ErrorCode.NpcNotFound => "상점 주인이 없습니다",
        (int)ErrorCode.NpcTooFar => "상점 주인과 너무 멉니다",
        (int)ErrorCode.ShopItemNotSold => "이 상점에서 팔지 않는 아이템입니다",
        _ => $"알 수 없는 오류({code})",
    };
}
