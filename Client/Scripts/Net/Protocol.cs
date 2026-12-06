using System.Buffers.Binary;
using System.Text;

namespace GameClient.Net;

// PacketId·UnitKind·ItemType·CurrencyType·ErrorCode·AttackReject 같은 열거형과 TaskKinds 값, Packets.MaxChatBytes·Pickup·Skills·
// ZoneLayout.AoiCellSize 같은 상수, **패킷과 그 안의 구조체(Packets.C2ZMove·Packets.Z2CUnitAppear·Packets.MailInfo ... record struct, 읽기·쓰기 포함)**는
// 서버와 같은 원본(Schema/*.yml)에서 생성된다(Gen/*.cs, yml 파일 하나 = 파일 하나). 고칠 때는 yml 을 고치고 scripts/codegen.ps1 을 돌린 뒤 구현한다.
// 생성 파일은 손으로 고치지 않는다. 여기에는 생성 코드가 쓰는 읽기·쓰기 틀(PacketWriter·PacketReader)과, 화면·봇이 부르는 얇은 함수만 둔다.

/// <summary>
/// 생성된 패킷·구조체(Gen/*.cs 의 <c>Packets.*</c> record struct)가 구현한다. <see cref="Packets.ToBytes{T}"/>·<see cref="Packets.TryRead{T}"/>가 이것으로 읽고 쓴다.
/// </summary>
public interface IPacketData<TSelf> where TSelf : struct, IPacketData<TSelf>
{
    /// <summary>와이어 바이트 수(문자열은 UTF-8 바이트 수). 쓰기 전에 버퍼를 한 번에 잡는다.</summary>
    int GetWireSize();

    void Write(ref PacketWriter writer);

    static abstract TSelf Read(ref PacketReader reader);
}

/// <summary>
/// 패킷 본문 쓰기. 서버 <c>Core::ByteWriter</c>와 같은 형식이다(<c>Core/Src/Packet/ByteTraits.h</c>): 정수·실수는 리틀 엔디안, 빈틈 없이 필드 크기만큼,
/// 문자열은 길이(uint16, UTF-8 바이트 수) + UTF-8 바이트, 목록·바이트는 개수(uint16) + 원소. 버퍼는 <see cref="IPacketData{TSelf}.GetWireSize"/>로 미리 잡는다.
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

    /// <summary>개수·길이(uint16). 넘으면 보내는 코드의 잘못이라 던진다(서버는 빈 본문을 보내 받는 쪽에서 걸리게 한다).</summary>
    public void WriteCount(int count)
    {
        if ((uint)count > ushort.MaxValue)
        {
            throw new InvalidOperationException($"개수·길이 {count} 가 uint16 상한을 넘는다");
        }

        WriteUInt16((ushort)count);
    }

    /// <summary>길이 + UTF-8. null 은 빈 문자열(기본값 record struct).</summary>
    public void WriteString(string? text)
    {
        text ??= string.Empty;
        var length = Encoding.UTF8.GetByteCount(text);
        WriteCount(length);
        Encoding.UTF8.GetBytes(text, buffer_[offset_..]);
        offset_ += length;
    }

    /// <summary>개수 + 바이트. null 은 빈 것.</summary>
    public void WriteBytes(byte[]? data)
    {
        data ??= [];
        WriteCount(data.Length);
        data.CopyTo(buffer_[offset_..]);
        offset_ += data.Length;
    }

    public static int SizeOf(string? text) => 2 + Encoding.UTF8.GetByteCount(text ?? string.Empty);

    /// <summary>가변 길이 원소의 목록: 개수(2) + 원소마다.</summary>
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
/// 패킷 본문 읽기. 신뢰할 수 없는 바이트라 예외 대신 <see cref="Ok"/>가 false 가 되고 그 뒤 읽기는 기본값을 돌려준다(서버 <c>Core::ByteReader</c>와 같다).
/// 형식만 본다: 모자란 바이트, 남은 바이트보다 큰 개수(거짓 개수로 큰 할당을 일으키지 않게). 더 길게 온 것은 통과한다(뒤에 붙은 새 필드).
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

    /// <summary>0 이 아니면 true(서버도 같다).</summary>
    public bool ReadBool() => ReadByte() != 0;

    public short ReadInt16() => Take(2) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt16LittleEndian(span) : (short)0;

    public ushort ReadUInt16() => Take(2) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt16LittleEndian(span) : (ushort)0;

    public int ReadInt32() => Take(4) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt32LittleEndian(span) : 0;

    public uint ReadUInt32() => Take(4) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt32LittleEndian(span) : 0;

    public long ReadInt64() => Take(8) is { IsEmpty: false } span ? BinaryPrimitives.ReadInt64LittleEndian(span) : 0;

    public ulong ReadUInt64() => Take(8) is { IsEmpty: false } span ? BinaryPrimitives.ReadUInt64LittleEndian(span) : 0;

    public float ReadSingle() => Take(4) is { IsEmpty: false } span ? BinaryPrimitives.ReadSingleLittleEndian(span) : 0f;

    /// <summary>개수(uint16). 남은 바이트보다 크면 실패하고 0(원소마다 1바이트 이상이라 그보다 많을 수 없다, 서버 ReadCount 와 같다).</summary>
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

    /// <summary>길이 + UTF-8. 바이트를 검사하지 않고 그대로 푼다(잘못된 UTF-8 은 대체 문자).</summary>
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

/// <summary>
/// 패킷 본문을 만들고 읽는다. 패킷 구조체와 읽기·쓰기는 생성 코드(Gen/*.cs, <c>Packets.C2ZMove</c> 등)이고, 여기는 화면·봇이 부르는 얇은 함수다.
/// 읽기는 신뢰할 수 없는 바이트라 예외 대신 <c>false</c>를 돌려준다(그 패킷 하나만 버린다).
/// </summary>
public static partial class Packets
{
    /// <summary><c>Packet::Header</c>: bodySize(2) + id(2).</summary>
    public const int HeaderSize = 4;

    /// <summary>서버 <c>Packet::Header::MaxBodySize()</c>와 같다(생성기 예산 검사·생성 바이트 테스트가 같은 값을 본다).</summary>
    public const int MaxBodySize = 8192;

    /// <summary>생성 패킷·구조체 하나를 바이트로. 크기를 먼저 재 한 번만 잡는다.</summary>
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

    /// <summary>생성 패킷·구조체 하나를 읽는다. 실패하면 false 와 기본값.</summary>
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
    /// C2WLogin: playerName + password + 직업(uint8). 직업은 <b>없는 이름을 새로 만들 때만</b> 쓴다(있는 계정은 그 계정의 직업).
    /// <see cref="CharacterClass.None"/>이면 서버가 만들지 않고 <see cref="ErrorText.ClassRequired"/>로 고르라고 답한다.
    /// </summary>
    public static byte[] Login(string name, string password, CharacterClass characterClass = CharacterClass.None) =>
        new C2WLogin(name, password, characterClass).ToBytes();

    /// <summary>C2ZMove: <c>Common::Position</c>(float x, float y).</summary>
    public static byte[] Move(float x, float y) => new C2ZMove(new Position(x, y)).ToBytes();

    /// <summary>C2ZAttack: 대상 unitId(int64) + 기술(uint8, skills.csv id). 대상 없는 기술(자기 둘레 원)은 대상 0.</summary>
    public static byte[] Attack(long target, byte skill) => new C2ZAttack(target, skill).ToBytes();

    /// <summary>C2ZChat: 길이 접두 문자열. 서버 상한을 넘으면 글자 단위로 잘라 깨진 UTF-8을 보내지 않는다.</summary>
    public static byte[] Chat(string text)
    {
        while (Encoding.UTF8.GetByteCount(text) > MaxChatBytes)
        {
            text = text[..^1];
        }

        return new C2ZChat(text).ToBytes();
    }

    /// <summary>C2ZEcho: data 를 그대로 돌려받는다. 보낸 시각(tick) 8바이트를 실어 왕복 시간을 잰다(data 의 뜻은 클라이언트가 정한다).</summary>
    public static byte[] Echo(long sentTicks)
    {
        var data = new byte[8];
        BinaryPrimitives.WriteInt64LittleEndian(data, sentTicks);
        return new C2ZEcho(data).ToBytes();
    }

    /// <summary>C2ZMailAdd: 제목 + 본문 + 보관 기간(int64 초). 나에게 우편 한 통(서버 우편 테스트용 요청).</summary>
    public static byte[] MailAdd(string title, string text, long durationSec) => new C2ZMailAdd(title, text, durationSec).ToBytes();

    /// <summary>C2ZMailDel: mailId(int64).</summary>
    public static byte[] MailDel(long mailId) => new C2ZMailDel(mailId).ToBytes();

    /// <summary>C2ZPickup: 룻 unitId(int64). 결과는 Z2CTaskResult로 온다.</summary>
    public static byte[] Pickup(long loot) => new C2ZPickup(loot).ToBytes();

    /// <summary>레벨·경험치(서버 <c>Common::LevelInfo</c>, 생성)의 손 코드 쪽.</summary>
    public readonly partial record struct LevelInfo
    {
        /// <summary>서버 <c>Common::kStartLevel</c>.</summary>
        public static readonly LevelInfo Start = new(1, 0);
    }

    /// <summary>
    /// Z2CPlayerSnapshot: 레벨·경험치 + 재화 목록(골드만 본다) + 가방 + 존이 가진 우편 수(존이 자르기 전) + 우편 목록(최신부터).
    /// 존에 들어갈 때마다 오므로 받으면 통째로 덮는다.
    /// </summary>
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

    /// <summary>W2CLogin: errorCode(int32) + playerId(int64) + playerName + 직업(uint8, 실패면 0) + 레벨·경험치(<see cref="LevelInfo"/>, 실패면 1·0).</summary>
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

    /// <summary>Z2CEnterZoneNotify: playerId(int64) + zoneId(uint32) = 12바이트.</summary>
    public static bool TryReadEnterZone(ReadOnlySpan<byte> body, out long playerId, out uint zoneId)
    {
        var ok = Z2CEnterZoneNotify.TryRead(body, out var enter);
        (playerId, zoneId) = (enter.PlayerId, enter.ZoneId);
        return ok;
    }

    /// <summary>
    /// Z2CMoveNotify: 개수(uint16) + [unitId(int64) + Position] 목록. 서버가 존 틱마다 받는 사람별로 시야 안
    /// 이동을 한 통에 모은다. 플레이어의 unitId는 playerId와 같아서 내 것인지는 입장 통지의 playerId와 비교한다
    /// (내 이동 확인도 여기 섞여 온다). 몬스터도 같은 통지로 움직인다. 좌표가 유한한 수가 아니면 통째로 버린다.
    /// </summary>
    public static bool TryReadMoves(ReadOnlySpan<byte> body, out UnitMove[] moves)
    {
        var ok = Z2CMoveNotify.TryRead(body, out var notify) && notify.Moves.All(move => IsFinite(move.Position));
        moves = ok ? notify.Moves : [];
        return ok;
    }

    /// <summary>Z2CUnitAppear: 개수(uint16) + UnitInfo(27바이트) 목록. 좌표가 유한한 수가 아니면 통째로 버린다.</summary>
    public static bool TryReadUnitAppear(ReadOnlySpan<byte> body, out UnitInfo[] units)
    {
        var ok = Z2CUnitAppear.TryRead(body, out var appear) && appear.Units.All(unit => IsFinite(unit.Position));
        units = ok ? appear.Units : [];
        return ok;
    }

    /// <summary>Z2CUnitDisappear: 개수(uint16) + unitId(int64) 목록.</summary>
    public static bool TryReadUnitDisappear(ReadOnlySpan<byte> body, out long[] unitIds)
    {
        var ok = Z2CUnitDisappear.TryRead(body, out var disappear);
        unitIds = disappear.UnitIds ?? [];
        return ok;
    }

    /// <summary>Z2CAttackRejected: target(8) + skill(1) + reason(1).</summary>
    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out byte reason) => TryReadAttackRejected(body, out _, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out long target, out byte reason) =>
        TryReadAttackRejected(body, out target, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out long target, out byte skill, out byte reason)
    {
        var ok = Z2CAttackRejected.TryRead(body, out var rejected);
        (target, skill, reason) = (rejected.Target, rejected.Skill, (byte)rejected.Reason);
        return ok;
    }

    /// <summary>
    /// Z2CTaskResult: errorCode(int32) + requestPacketId(uint16) + requestId(int64) + 태스크 목록(개수 uint16 + TaskRecord...).
    /// 성공이면 서버가 적용한 변경이 그대로 오고, 실패면 오류 코드만 오고 목록은 빈다.
    /// </summary>
    public static bool TryReadTaskResult(ReadOnlySpan<byte> body, out int errorCode, out ushort requestPacketId, out TaskRecord[] tasks)
    {
        var ok = Z2CTaskResult.TryRead(body, out var result);
        (errorCode, requestPacketId, tasks) = (result.ErrorCode, result.RequestPacketId, result.Tasks ?? []);
        return ok;
    }

    /// <summary>
    /// Z2CLevelUpNotify: unitId(8) + 레벨(1) + hp(4) + maxHp(4) = 17바이트. 레벨이 오른 사람 둘레(나 포함)에 온다. hp·maxHp 는 오른 뒤 값
    /// (살아 있으면 가득, 쓰러져 있으면 hp 0). 내 경험치·레벨 숫자의 정답은 같은 일의 Z2CTaskResult(<see cref="TaskKinds.LevelUpdate"/>)다.
    /// </summary>
    public static bool TryReadLevelUp(ReadOnlySpan<byte> body, out long unitId, out byte level, out int hp, out int maxHp)
    {
        var ok = Z2CLevelUpNotify.TryRead(body, out var notify);
        (unitId, level, hp, maxHp) = (notify.UnitId, notify.Level, notify.Hp, notify.MaxHp);
        return ok;
    }

    /// <summary>Z2CRespawnNotify: unitId(8) + Position(8) + hp(4) = 20바이트. 좌표가 유한한 수가 아니면 false.</summary>
    public static bool TryReadRespawn(ReadOnlySpan<byte> body, out long unitId, out float x, out float y, out int hp)
    {
        var ok = Z2CRespawnNotify.TryRead(body, out var notify);
        (unitId, x, y, hp) = (notify.UnitId, notify.Position.X, notify.Position.Y, notify.Hp);
        return ok && IsFinite(notify.Position);
    }

    /// <summary>Z2CChatNotify: senderPlayerId(int64) + 메시지.</summary>
    public static bool TryReadChat(ReadOnlySpan<byte> body, out long sender, out string text)
    {
        var ok = Z2CChatNotify.TryRead(body, out var chat);
        (sender, text) = (chat.SenderPlayerId, chat.Message ?? string.Empty);
        return ok;
    }

    /// <summary>Z2CEcho: 보낸 data 그대로. <see cref="Echo"/>가 실은 8바이트 시각이 아니면 false.</summary>
    public static bool TryReadEcho(ReadOnlySpan<byte> body, out long sentTicks)
    {
        var ok = Z2CEcho.TryRead(body, out var echo) && echo.Data.Length == 8;
        sentTicks = ok ? BinaryPrimitives.ReadInt64LittleEndian(echo.Data) : 0;
        return ok;
    }

    private static bool IsFinite(Position position) => float.IsFinite(position.X) && float.IsFinite(position.Y);
}

/// <summary>
/// UnitOfWork 태스크 해석. 종류 값은 서버 <c>Common::ETaskType</c>(상위 8비트 카테고리 + 하위 8비트 세부 동작)과 같다.
/// 본문 배치는 서버 <c>ZoneUnitOfWork::MakeTaskRecords</c>와 같아야 한다(값은 생성 구조체 Packets.MailInfo·LevelInfo·CurrencyInfo·ItemStack 로 읽는다).
/// </summary>
public static partial class TaskKinds
{
    /// <summary>우편 추가(New)·삭제(Prev): MailInfo 하나 전체.</summary>
    public static bool TryReadMail(ReadOnlySpan<byte> payload, out Packets.MailInfo mail) => Packets.MailInfo.TryRead(payload, out mail);

    /// <summary>레벨·경험치 갱신: 새 값(<see cref="Packets.LevelInfo"/>) + 이전 값. 처치 경험치로 서버가 스스로 연 일(요청 번호 0)이다.</summary>
    public static bool TryReadLevel(ReadOnlySpan<byte> payload, out Packets.LevelInfo level, out Packets.LevelInfo previous)
    {
        var reader = new PacketReader(payload);
        level = Packets.LevelInfo.Read(ref reader);
        previous = Packets.LevelInfo.Read(ref reader);
        return reader.Ok;
    }

    /// <summary>재화 갱신: 종류·새 값(<see cref="Packets.CurrencyInfo"/>) + 이전 값(8). 골드만 본다.</summary>
    public static bool TryReadGold(ReadOnlySpan<byte> payload, out long gold, out long previous)
    {
        var reader = new PacketReader(payload);
        var currency = Packets.CurrencyInfo.Read(ref reader);
        var before = reader.ReadInt64();
        var ok = reader.Ok && currency.Type == CurrencyType.Gold;
        (gold, previous) = ok ? (currency.Amount, before) : (0, 0);
        return ok;
    }

    /// <summary>새 묶음: <see cref="Packets.ItemStack"/>(itemId(8) + 종류(2) + 개수(4)).</summary>
    public static bool TryReadItemAdd(ReadOnlySpan<byte> payload, out long itemId, out ItemType type, out int count)
    {
        var ok = Packets.ItemStack.TryRead(payload, out var stack);
        (itemId, type, count) = (stack.ItemId, stack.ItemType, stack.Count);
        return ok;
    }

    /// <summary>개수 변경: <see cref="Packets.ItemStack"/>(새 개수) + 이전 개수(4).</summary>
    public static bool TryReadItemCount(ReadOnlySpan<byte> payload, out long itemId, out ItemType type, out int count)
    {
        var reader = new PacketReader(payload);
        var stack = Packets.ItemStack.Read(ref reader);
        reader.ReadInt32();
        var ok = reader.Ok;
        (itemId, type, count) = ok ? (stack.ItemId, stack.ItemType, stack.Count) : (0, ItemType.None, 0);
        return ok;
    }
}

/// <summary>서버 <c>Common::EErrorCode</c> 중 로그인에 쓰는 값의 설명.</summary>
public static class ErrorText
{
    /// <summary>서버 <c>LoginClassRequired</c>: 없는 이름이라 새로 만든다 -- 직업을 골라 같은 요청을 다시 보낸다(실패가 아니다).</summary>
    public const int ClassRequired = (int)ErrorCode.LoginClassRequired;

    public static string Describe(int code) => code switch
    {
        (int)ErrorCode.Success => "성공",
        (int)ErrorCode.InvalidPayload => "본문 파싱 실패",
        (int)ErrorCode.LoginInvalidInput => "이름과 비밀번호를 확인하세요(비었거나 너무 깁니다)",
        (int)ErrorCode.LoginWrongPassword => "비밀번호가 다릅니다",
        (int)ErrorCode.LoginDbFailure => "서버가 DB에 접근하지 못했습니다",
        (int)ErrorCode.LoginAlreadyAuthenticated => "이미 로그인한 연결입니다",
        (int)ErrorCode.LoginNoZoneAvailable => "입장할 존 서버가 아직 붙지 않았습니다",
        (int)ErrorCode.LoginInProgress => "앞선 로그인을 처리하는 중입니다",
        (int)ErrorCode.LoginPreviousSessionClosing => "같은 계정의 앞선 접속이 아직 나가는 중입니다. 잠시 뒤 다시 시도하세요",
        ClassRequired => "새 캐릭터입니다. 직업을 고르세요",
        _ => $"알 수 없는 오류({code})",
    };
}

/// <summary>
/// 존 격자. 저장소 <c>Data/zones.csv</c>를 <b>서버(ZoneServer <c>ZoneTable</c>)와 같은 규칙으로</b> 읽는다 -- 같은 파일이라 화면의
/// 경계와 실제 핸드오프 지점이 어긋나지 않는다. 서버와 같은 두 단계다(클라이언트 <c>GameData.Load</c>, StressBot 시작):
/// <list type="bullet">
/// <item><see cref="Load"/>: 줄마다 형식·범위, 같은 표 안의 겹침(id, 같은 칸에 두 존, 존마다 다른 한 변, 시야 칸 25 의 배수가 아닌 한 변)</item>
/// <item><see cref="PostLoad"/>: 표 전체를 봐야 아는 것(빈 칸 없는 격자) 검사, 좌표 → 존 격자 만들기. 통과해야 바뀐다</item>
/// </list>
/// 틀리면 <see cref="InvalidDataException"/>을 던지고 전에 읽은 배치는 그대로다.
/// <code>
///   y:[200,400)   존 1   존 2      (행 0 이 위쪽)
///   y:[0,200)     존 3   존 4
///                 x:[0,200)  x:[200,400)
/// </code>
/// </summary>
public static partial class ZoneLayout
{
    private static Dictionary<uint, Zone> zones_ = [];
    private static uint[,] grid_ = new uint[0, 0];

    // Load 가 채우고 PostLoad 가 검사해 넘긴다.
    private static (string Name, Dictionary<uint, Zone> Zones, float Size)? pending_;

    /// <summary>zones.csv 한 줄.</summary>
    public readonly record struct Zone(uint Id, string Name, int Column, int Row) : IDataRow
    {
        public uint Key => Id;
    }

    public static float ZoneSize { get; private set; }
    public static int ZonesPerRow { get; private set; }
    public static int ZoneRows { get; private set; }
    public static int ZoneCount => zones_.Count;
    public static float WorldMaxX => ZoneSize * ZonesPerRow;
    public static float WorldMaxY => ZoneSize * ZoneRows;

    /// <summary>존 id 오름차순.</summary>
    public static IReadOnlyList<uint> Ids { get; private set; } = [];

    /// <summary>id → 줄. <c>GameData</c>가 <c>Get&lt;Zone&gt;</c>으로 내준다.</summary>
    public static IReadOnlyDictionary<uint, Zone> Rows => zones_;

    public static void Load(CsvTable table)
    {
        var zones = new Dictionary<uint, Zone>();
        var size = 0f;
        foreach (var row in table.Rows)
        {
            var id = (uint)row.Int("id", 1, 10_000);
            var zone = new Zone(id, row.Text("name"), row.Int("column", 0, 63), row.Int("row", 0, 63));
            var zoneSize = row.Float("size", AoiCellSize, 10_000f);
            if (zones.ContainsKey(id))
            {
                throw new InvalidDataException($"{row.Where("id")} 존 {id} 이 겹친다");
            }

            if (zones.Values.FirstOrDefault(other => other.Column == zone.Column && other.Row == zone.Row) is { Id: > 0 } same)
            {
                throw new InvalidDataException($"{row.Where("column")} 칸 ({zone.Column},{zone.Row}) 에 존 {same.Id} 이 이미 있다");
            }

            if (size != 0f && zoneSize != size)
            {
                throw new InvalidDataException($"{row.Where("size")} 한 변 {zoneSize} 이 다른 존의 {size} 와 다르다");
            }

            if (zoneSize % AoiCellSize != 0f)
            {
                throw new InvalidDataException($"{row.Where("size")} 한 변 {zoneSize} 이 시야 칸 {AoiCellSize} 의 배수가 아니다");
            }

            size = zoneSize;
            zones[id] = zone;
        }

        pending_ = (table.Name, zones, size);
    }

    public static void PostLoad()
    {
        if (pending_ is not { } pending)
        {
            throw new InvalidOperationException("ZoneLayout.Load 전에 PostLoad 를 불렀다");
        }

        pending_ = null;
        var (name, zones, size) = pending;
        if (zones.Count == 0)
        {
            throw new InvalidDataException($"{name} 에 존이 하나도 없다");
        }

        var columns = zones.Values.Max(zone => zone.Column) + 1;
        var rows = zones.Values.Max(zone => zone.Row) + 1;
        if (zones.Count != columns * rows)
        {
            throw new InvalidDataException($"{name} 격자 {columns}x{rows} 에 빈 칸이 있다(존 {zones.Count}개)");
        }

        var grid = new uint[columns, rows];
        foreach (var zone in zones.Values)
        {
            grid[zone.Column, zone.Row] = zone.Id;
        }

        zones_ = zones;
        grid_ = grid;
        ZoneSize = size;
        ZonesPerRow = columns;
        ZoneRows = rows;
        Ids = [.. zones.Keys.Order()];
    }

    public static bool IsValid(uint zoneId) => zones_.ContainsKey(zoneId);

    /// <summary>존 이름(zones.csv 의 name). 모르는 존이면 번호.</summary>
    public static string NameOf(uint zoneId) => zones_.TryGetValue(zoneId, out var zone) ? zone.Name : $"존 {zoneId}";

    /// <summary>좌표가 속한 존. 행 0이 위쪽이라 y가 큰 쪽이 행 0 이다. 월드 밖 좌표는 가장 가까운 칸.</summary>
    public static uint ZoneIdOf(float x, float y)
    {
        var column = Math.Clamp((int)(x / ZoneSize), 0, ZonesPerRow - 1);
        var row = Math.Clamp(ZoneRows - 1 - (int)(y / ZoneSize), 0, ZoneRows - 1);
        return grid_[column, row];
    }

    public static (int Column, int Row) CellOf(uint zoneId)
    {
        var zone = zones_[zoneId];
        return (zone.Column, zone.Row);
    }

    public static float MinXOf(uint zoneId) => CellOf(zoneId).Column * ZoneSize;

    public static float MinYOf(uint zoneId) => (ZoneRows - 1 - CellOf(zoneId).Row) * ZoneSize;

    public static (float X, float Y) CenterOf(uint zoneId) =>
        (MinXOf(zoneId) + (ZoneSize * 0.5f), MinYOf(zoneId) + (ZoneSize * 0.5f));

    /// <summary>
    /// README의 기본 실행 배치(<c>ZoneServer.exe 1,2</c> / <c>ZoneServer.exe 3,4</c>)에서 이 존을 맡는 프로세스.
    /// 가로 이동은 같은 프로세스 안, 세로 이동은 프로세스(TCP 링크)를 넘는 핸드오프다.
    /// </summary>
    public static string ProcessOf(uint zoneId) => CellOf(zoneId).Row == 0 ? "ZoneServer A" : "ZoneServer B";
}
