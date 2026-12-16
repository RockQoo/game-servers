using System.Buffers.Binary;
using System.Text;

namespace GameClient.Net;

// 열거형·상수·패킷과 그 구조체는 서버와 같은 원본 Shared/Schema/*.yml 에서 생성된다(Gen/*.cs, 손으로 고치지 않는다: yml → Scripts/codegen.ps1 → 구현).
// 여기는 생성 코드가 쓰는 읽기·쓰기 틀과 화면·봇이 부르는 얇은 함수만 둔다.

public interface IPacketData<TSelf> where TSelf : struct, IPacketData<TSelf>
{
    /// <summary>문자열은 UTF-8 바이트 수로 센다. 쓰기 전에 버퍼를 한 번에 잡으려고 쓴다.</summary>
    Int32 GetWireSize();

    void Write(ref PacketWriter writer);

    static abstract TSelf Read(ref PacketReader reader);
}

/// <summary>
/// 서버 <c>Core::ByteWriter</c>와 같은 형식이다(<c>Core/Src/Packet/ByteTraits.h</c>). 전제: 버퍼는
/// <see cref="IPacketData{TSelf}.GetWireSize"/>로 미리 잡는다.
/// </summary>
public ref struct PacketWriter
{
    private readonly Span<Byte> _buffer;
    private Int32 _offset;

    public PacketWriter(Span<Byte> buffer)
    {
        _buffer = buffer;
        _offset = 0;
    }

    public readonly Int32 Written => _offset;

    public void WriteByte(Byte value) => _buffer[_offset++] = value;

    public void WriteSByte(SByte value) => _buffer[_offset++] = (Byte)value;

    public void WriteBool(bool value) => _buffer[_offset++] = value ? (Byte)1 : (Byte)0;

    public void WriteInt16(Int16 value)
    {
        BinaryPrimitives.WriteInt16LittleEndian(_buffer[_offset..], value);
        _offset += sizeof(Int16);
    }

    public void WriteUInt16(UInt16 value)
    {
        BinaryPrimitives.WriteUInt16LittleEndian(_buffer[_offset..], value);
        _offset += sizeof(UInt16);
    }

    public void WriteInt32(Int32 value)
    {
        BinaryPrimitives.WriteInt32LittleEndian(_buffer[_offset..], value);
        _offset += sizeof(Int32);
    }

    public void WriteUInt32(UInt32 value)
    {
        BinaryPrimitives.WriteUInt32LittleEndian(_buffer[_offset..], value);
        _offset += sizeof(UInt32);
    }

    public void WriteInt64(Int64 value)
    {
        BinaryPrimitives.WriteInt64LittleEndian(_buffer[_offset..], value);
        _offset += sizeof(Int64);
    }

    public void WriteUInt64(UInt64 value)
    {
        BinaryPrimitives.WriteUInt64LittleEndian(_buffer[_offset..], value);
        _offset += sizeof(UInt64);
    }

    public void WriteSingle(float value)
    {
        BinaryPrimitives.WriteSingleLittleEndian(_buffer[_offset..], value);
        _offset += sizeof(float);
    }

    /// <summary>uint16 을 넘으면 보내는 코드의 잘못이라 던진다(서버는 빈 본문을 보내 받는 쪽에서 걸리게 한다).</summary>
    public void WriteCount(Int32 count)
    {
        if ((UInt32)count > UInt16.MaxValue)
        {
            throw new InvalidOperationException($"개수·길이 {count} 가 uint16 상한을 넘는다");
        }

        WriteUInt16((UInt16)count);
    }

    /// <summary>null(기본값 record struct)은 빈 문자열.</summary>
    public void WriteString(string? text)
    {
        text ??= string.Empty;
        var length = Encoding.UTF8.GetByteCount(text);
        WriteCount(length);
        Encoding.UTF8.GetBytes(text, _buffer[_offset..]);
        _offset += length;
    }

    /// <summary>null 은 빈 것.</summary>
    public void WriteBytes(Byte[]? data)
    {
        data ??= [];
        WriteCount(data.Length);
        data.CopyTo(_buffer[_offset..]);
        _offset += data.Length;
    }

    public static Int32 SizeOf(string? text) => 2 + Encoding.UTF8.GetByteCount(text ?? string.Empty);

    public static Int32 SizeOf<T>(T[]? items) where T : struct, IPacketData<T>
    {
        var size = 2;
        foreach (var item in items ?? Array.Empty<T>())
        {
            size += item.GetWireSize();
        }

        return size;
    }

    public static Int32 SizeOf(string[]? items)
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
/// 신뢰할 수 없는 바이트라 예외 대신 <see cref="IsOk"/>가 false 가 되고 그 뒤 읽기는 기본값을 돌려준다(서버 <c>Core::ByteReader</c>와 같다).
/// 형식만 본다. 남은 바이트보다 큰 개수는 실패(거짓 개수로 큰 할당을 일으키지 않게), 더 길게 온 것은 통과한다(뒤에 붙은 새 필드).
/// </summary>
public ref struct PacketReader
{
    private readonly ReadOnlySpan<Byte> _body;
    private Int32 _offset;
    private bool _isOk;

    public PacketReader(ReadOnlySpan<Byte> body)
    {
        _body = body;
        _offset = 0;
        _isOk = true;
    }

    public readonly bool IsOk => _isOk;

    /// <summary>다 읽었는데 남으면 쓴 쪽과 모양이 다르다(태스크 본문 읽기가 본다).</summary>
    public readonly Int32 Remaining => _body.Length - _offset;

    private ReadOnlySpan<Byte> Take(Int32 size)
    {
        if (!_isOk || _body.Length - _offset < size)
        {
            _isOk = false;
            return default;
        }

        var span = _body.Slice(_offset, size);
        _offset += size;
        return span;
    }

    public Byte ReadByte() => Take(1) is { IsEmpty: false } span ? span[0] : (Byte)0;

    public SByte ReadSByte() => (SByte)ReadByte();

    public bool ReadBool() => ReadByte() != 0;

    public Int16 ReadInt16() =>
        Take(sizeof(Int16)) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt16LittleEndian(span) : (Int16)0;

    public UInt16 ReadUInt16() =>
        Take(sizeof(UInt16)) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt16LittleEndian(span) : (UInt16)0;

    public Int32 ReadInt32() =>
        Take(sizeof(Int32)) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt32LittleEndian(span) : 0;

    public UInt32 ReadUInt32() =>
        Take(sizeof(UInt32)) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt32LittleEndian(span) : 0;

    public Int64 ReadInt64() =>
        Take(sizeof(Int64)) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt64LittleEndian(span) : 0;

    public UInt64 ReadUInt64() =>
        Take(sizeof(UInt64)) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt64LittleEndian(span) : 0;

    public float ReadSingle() =>
        Take(sizeof(float)) is { IsEmpty: false } span ? BinaryPrimitives.ReadSingleLittleEndian(span) : 0f;

    /// <summary>남은 바이트보다 크면 실패하고 0: 원소마다 1바이트 이상이라 그보다 많을 수 없다(서버 ReadCount 와 같다).</summary>
    public Int32 ReadCount()
    {
        var count = ReadUInt16();
        if (count > _body.Length - _offset)
        {
            _isOk = false;
            return 0;
        }

        return count;
    }

    /// <summary>바이트를 검사하지 않고 그대로 푼다(잘못된 UTF-8 은 대체 문자).</summary>
    public string ReadString()
    {
        var length = ReadCount();
        var span = Take(length);
        return _isOk ? Encoding.UTF8.GetString(span) : string.Empty;
    }

    public Byte[] ReadBytes()
    {
        var length = ReadCount();
        var span = Take(length);
        return _isOk ? span.ToArray() : [];
    }
}

/// <summary>읽기는 신뢰할 수 없는 바이트라 예외 대신 <c>false</c>를 돌려준다(그 패킷 하나만 버린다).</summary>
public static partial class Packets
{
    /// <summary>서버 <c>Core::PacketHeader</c>: bodySize(4) + id(2).</summary>
    public const Int32 HeaderSize = 6;

    /// <summary>헤더 안 id 자리: bodySize(uint32) 바로 뒤.</summary>
    public const Int32 HeaderIdOffset = sizeof(UInt32);

    public static Byte[] ToBytes<T>(in T value) where T : struct, IPacketData<T>
    {
        var bodyBytes = new Byte[value.GetWireSize()];
        var writer = new PacketWriter(bodyBytes);
        value.Write(ref writer);
        if (writer.Written != bodyBytes.Length)
        {
            throw new InvalidOperationException(
                $"{typeof(T).Name}: 잰 크기 {bodyBytes.Length} 와 쓴 크기 {writer.Written} 가 다르다");
        }

        return bodyBytes;
    }

    /// <summary>실패하면 false 와 기본값.</summary>
    public static bool TryRead<T>(ReadOnlySpan<Byte> body, out T value) where T : struct, IPacketData<T>
    {
        var reader = new PacketReader(body);
        value = T.Read(ref reader);
        if (!reader.IsOk)
        {
            value = default;
        }

        return reader.IsOk;
    }

    /// <summary>
    /// 직업은 없는 이름을 새로 만들 때만 쓴다(있는 계정은 그 계정의 직업).
    /// <see cref="CharacterClass.None"/>이면 서버가 만들지 않고 <see cref="ErrorText.ClassRequired"/>로 고르라고 답한다.
    /// </summary>
    public static Byte[] Login(string name, string password, CharacterClass characterClass = CharacterClass.None) =>
        new C2WLogin(name, password, characterClass).ToBytes();

    // 이보다 가까우면 방향을 정하지 못한다(실수 오차)
    private const float MinAimLength = 0.0001f;

    public static Byte[] Move(float x, float y) => new C2ZMove(new Position(x, y)).ToBytes();

    /// <summary>
    /// 대상 없는 기술(자기 둘레 원)은 대상 0. <paramref name="aim"/>은 보는 방향(길이 1, <see cref="AimToward"/>) -- 서버는 대상이 0 인 조준 기술을
    /// 이쪽으로 쓰고, 길이가 1 이 아니면 BadAim 으로 거절한다.
    /// </summary>
    public static Byte[] Attack(Int64 target, Byte skill, Direction aim) => new C2ZAttack(target, skill, aim).ToBytes();

    /// <summary>from 에서 to 쪽 길이 1 방향. 겹쳐 방향을 못 정하면 +x.</summary>
    public static Direction AimToward(float fromX, float fromY, float toX, float toY)
    {
        var dx = toX - fromX;
        var dy = toY - fromY;
        var length = MathF.Sqrt((dx * dx) + (dy * dy));
        return length > MinAimLength ? new Direction(dx / length, dy / length) : new Direction(1f, 0f);
    }

    /// <summary>서버 상한을 넘으면 글자 단위로 잘라 깨진 UTF-8을 보내지 않는다.</summary>
    public static Byte[] Chat(string text)
    {
        while (Encoding.UTF8.GetByteCount(text) > MaxChatBytes)
        {
            text = text[..^1];
        }

        return new C2ZChat(text).ToBytes();
    }

    /// <summary>서버는 data 를 그대로 돌려준다(뜻은 클라이언트가 정한다). 보낸 시각을 실어 왕복 시간을 잰다.</summary>
    public static Byte[] Echo(Int64 sentTicks)
    {
        var data = new Byte[sizeof(Int64)];
        BinaryPrimitives.WriteInt64LittleEndian(data, sentTicks);
        return new C2ZEcho(data).ToBytes();
    }

    /// <summary>나에게 우편 한 통(서버 우편 테스트용 요청).</summary>
    public static Byte[] MailAdd(string title, string text, Int64 durationSec) =>
        new C2ZMailAdd(title, text, durationSec).ToBytes();

    public static Byte[] MailDel(Int64 mailId) => new C2ZMailDel(mailId).ToBytes();

    /// <summary>결과는 Z2CTaskResult로 온다.</summary>
    public static Byte[] Pickup(Int64 loot) => new C2ZPickup(loot).ToBytes();

    public readonly partial record struct LevelInfo
    {
        /// <summary>서버 <c>Common::kStartLevel</c>.</summary>
        public static readonly LevelInfo Start = new(1, 0);
    }

    /// <summary>존에 들어갈 때마다 오므로 받으면 통째로 덮는다. totalMails 는 존이 자르기 전 수.</summary>
    public static bool TryReadPlayerSnapshot(ReadOnlySpan<Byte> body, out LevelInfo level, out Int64 gold,
        out List<ItemStack> items,
        out Int32 totalMails, out List<MailInfo> mails)
    {
        var isOk = Z2CPlayerSnapshot.TryRead(body, out var snapshot);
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
        return isOk;
    }

    public static bool TryReadLoginResult(ReadOnlySpan<Byte> body, out Int32 errorCode, out Int64 playerId,
        out string name,
        out CharacterClass characterClass) =>
        TryReadLoginResult(body, out errorCode, out playerId, out name, out characterClass, out _);

    public static bool TryReadLoginResult(ReadOnlySpan<Byte> body, out Int32 errorCode, out Int64 playerId,
        out string name,
        out CharacterClass characterClass, out LevelInfo level)
    {
        var isOk = W2CLogin.TryRead(body, out var login);
        errorCode = (Int32)login.ErrorCode;
        playerId = login.PlayerId;
        name = login.PlayerName ?? string.Empty;
        characterClass = login.CharacterClass;
        level = login.Level;
        return isOk;
    }

    public static bool TryReadEnterZone(ReadOnlySpan<Byte> body, out Int64 playerId, out UInt32 zoneId)
    {
        var isOk = Z2CEnterZoneNotify.TryRead(body, out var enter);
        (playerId, zoneId) = (enter.PlayerId, enter.ZoneId);
        return isOk;
    }

    /// <summary>
    /// 플레이어의 unitId는 playerId와 같아 내 것인지는 입장 통지의 playerId와 비교한다(내 이동 확인도 여기 섞여 온다).
    /// 좌표가 유한한 수가 아니면 통째로 버린다.
    /// </summary>
    public static bool TryReadMoves(ReadOnlySpan<Byte> body, out UnitMove[] moves)
    {
        var isOk = Z2CMoveNotify.TryRead(body, out var notify) && notify.Moves.All(move => IsFinite(move.Position));
        moves = isOk ? notify.Moves : [];
        return isOk;
    }

    /// <summary>좌표가 유한한 수가 아니면 통째로 버린다.</summary>
    public static bool TryReadUnitAppear(ReadOnlySpan<Byte> body, out UnitInfo[] units)
    {
        var isOk = Z2CUnitAppear.TryRead(body, out var appear) && appear.Units.All(unit => IsFinite(unit.Position));
        units = isOk ? appear.Units : [];
        return isOk;
    }

    public static bool TryReadUnitDisappear(ReadOnlySpan<Byte> body, out Int64[] unitIds)
    {
        var isOk = Z2CUnitDisappear.TryRead(body, out var disappear);
        unitIds = disappear.UnitIds ?? [];
        return isOk;
    }

    public static bool TryReadAttackRejected(ReadOnlySpan<Byte> body, out Byte reason) =>
        TryReadAttackRejected(body, out _, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<Byte> body, out Int64 target, out Byte reason) =>
        TryReadAttackRejected(body, out target, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<Byte> body, out Int64 target, out Byte skill, out Byte reason)
    {
        var isOk = Z2CAttackRejected.TryRead(body, out var rejected);
        (target, skill, reason) = (rejected.Target, rejected.Skill, (Byte)rejected.Reason);
        return isOk;
    }

    /// <summary>성공이면 서버가 적용한 변경이 그대로 오고, 실패면 오류 코드만 오고 목록은 빈다.</summary>
    public static bool TryReadTaskResult(ReadOnlySpan<Byte> body, out Int32 errorCode, out UInt16 requestPacketId,
        out TaskRecord[] tasks)
    {
        var isOk = Z2CTaskResult.TryRead(body, out var result);
        (errorCode, requestPacketId, tasks) = (result.ErrorCode, result.RequestPacketId, result.Tasks ?? []);
        return isOk;
    }

    /// <summary>
    /// 레벨이 오른 사람 둘레(나 포함)에 온다. hp·maxHp 는 오른 뒤 값(살아 있으면 가득, 쓰러져 있으면 hp 0).
    /// 내 경험치·레벨 숫자의 정답은 같은 일의 Z2CTaskResult(<see cref="TaskKinds.LevelUpdate"/>)다.
    /// </summary>
    public static bool TryReadLevelUp(ReadOnlySpan<Byte> body, out Int64 unitId, out Byte level, out Int32 hp,
        out Int32 maxHp)
    {
        var isOk = Z2CLevelUpNotify.TryRead(body, out var notify);
        (unitId, level, hp, maxHp) = (notify.UnitId, notify.Level, notify.Hp, notify.MaxHp);
        return isOk;
    }

    /// <summary>좌표가 유한한 수가 아니면 false.</summary>
    public static bool TryReadRespawn(ReadOnlySpan<Byte> body, out Int64 unitId, out float x, out float y, out Int32 hp)
    {
        var isOk = Z2CRespawnNotify.TryRead(body, out var notify);
        (unitId, x, y, hp) = (notify.UnitId, notify.Position.X, notify.Position.Y, notify.Hp);
        return isOk && IsFinite(notify.Position);
    }

    public static bool TryReadChat(ReadOnlySpan<Byte> body, out Int64 sender, out string text)
    {
        var isOk = Z2CChatNotify.TryRead(body, out var chat);
        (sender, text) = (chat.SenderPlayerId, chat.Message ?? string.Empty);
        return isOk;
    }

    /// <summary><see cref="Echo"/>가 실은 8바이트 시각이 아니면 false.</summary>
    public static bool TryReadEcho(ReadOnlySpan<Byte> body, out Int64 sentTicks)
    {
        var isOk = Z2CEcho.TryRead(body, out var echo) && echo.Data.Length == sizeof(Int64);
        sentTicks = isOk ? BinaryPrimitives.ReadInt64LittleEndian(echo.Data) : 0;
        return isOk;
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
    public static bool TryReadPaired<T>(Packets.TaskRecord task, UInt16 kind, out T next, out T prev)
        where T : struct, IPacketData<T>
    {
        if (task.Kind != kind)
        {
            (next, prev) = (default, default);
            return false;
        }

        var reader = new PacketReader(task.Payload);
        next = T.Read(ref reader);
        prev = T.Read(ref reader);
        var isOk = reader.IsOk && reader.Remaining == 0;
        if (!isOk)
        {
            (next, prev) = (default, default);
        }

        return isOk;
    }
}

public static class ErrorText
{
    /// <summary>실패가 아니다: 없는 이름이라 새로 만들려면 직업을 골라 같은 요청을 다시 보낸다.</summary>
    public const Int32 ClassRequired = (Int32)ErrorCode.LoginClassRequired;

    public static string Describe(Int32 code) => code switch
    {
        (Int32)ErrorCode.Success => "성공",
        (Int32)ErrorCode.InvalidPayload => "본문 파싱 실패",
        (Int32)ErrorCode.RequestAborted => "서버 처리 중 오류가 나서 되돌렸습니다",
        (Int32)ErrorCode.TaskWriteFailed => "서버가 결과를 만들지 못해 되돌렸습니다",
        (Int32)ErrorCode.TaskSendFailed => "서버가 결과를 저장하지 못했습니다. 다시 접속하면 저장된 값으로 맞춰집니다",
        (Int32)ErrorCode.LoginInvalidInput => "이름과 비밀번호를 확인하세요(비었거나 너무 깁니다)",
        (Int32)ErrorCode.LoginWrongPassword => "비밀번호가 다릅니다",
        (Int32)ErrorCode.LoginDbFailure => "서버가 DB에 접근하지 못했습니다",
        (Int32)ErrorCode.LoginAlreadyAuthenticated => "이미 로그인한 연결입니다",
        (Int32)ErrorCode.LoginNoZoneAvailable => "입장할 존 서버가 아직 붙지 않았습니다",
        (Int32)ErrorCode.LoginInProgress => "앞선 로그인을 처리하는 중입니다",
        (Int32)ErrorCode.LoginPreviousSessionClosing => "같은 계정의 앞선 접속이 아직 나가는 중입니다. 잠시 뒤 다시 시도하세요",
        ClassRequired => "새 캐릭터입니다. 직업을 고르세요",
        (Int32)ErrorCode.LoginOfflineTokenInvalid => "오프라인 봇 토큰이 틀렸거나 시간이 지났습니다",
        (Int32)ErrorCode.OfflineNotInZone => "존에 들어간 뒤에 오프라인 모드를 켤 수 있습니다",
        (Int32)ErrorCode.OfflineBotServerDown => "봇 서버가 붙어 있지 않습니다",
        (Int32)ErrorCode.OfflineInvalidPath => $"경로가 틀렸습니다(1~{Packets.C2WOfflineStart.MaxWaypoints}개, 월드 안 좌표)",
        (Int32)ErrorCode.OfflineInvalidSkill => "공격 기술이 틀렸습니다",
        (Int32)ErrorCode.OfflineAlreadyBot => "이미 봇이 조종하는 접속입니다",
        (Int32)ErrorCode.OfflineAlreadyStarted => "앞서 시작한 오프라인 모드를 기다리는 중입니다",
        (Int32)ErrorCode.NotEnoughCurrency => "골드가 모자랍니다",
        (Int32)ErrorCode.CurrencyOverflow => "골드를 더 가질 수 없습니다",
        (Int32)ErrorCode.BagFull => "가방이 가득 찼습니다",
        (Int32)ErrorCode.ItemNotFound => "가방에 없는 아이템입니다",
        (Int32)ErrorCode.InvalidItemCount => "개수가 맞지 않습니다",
        (Int32)ErrorCode.ItemNotUsable => "먹을 수 없는 아이템입니다",
        (Int32)ErrorCode.ItemUserDead => "쓰러진 동안은 먹을 수 없습니다",
        (Int32)ErrorCode.ItemNotSellable => "상점이 사지 않는 아이템입니다",
        (Int32)ErrorCode.ItemNoEffect => "이미 가득 차 있습니다",
        (Int32)ErrorCode.ZoneTransferInProgress => "존을 옮기는 중입니다",
        (Int32)ErrorCode.NpcNotFound => "상점 주인이 없습니다",
        (Int32)ErrorCode.NpcTooFar => "상점 주인과 너무 멉니다",
        (Int32)ErrorCode.ShopItemNotSold => "이 상점에서 팔지 않는 아이템입니다",
        _ => $"알 수 없는 오류({code})",
    };
}
