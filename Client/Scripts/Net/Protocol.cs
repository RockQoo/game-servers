using System.Buffers.Binary;
using System.Text;

namespace GameClient.Net;

/// <summary>
/// 이 클라이언트가 쓰는 패킷 번호. 서버 <c>Server/Common/Src/PacketId.h</c>와 값이 같아야 한다.
/// 클라이언트가 보거나 보내는 대역(C2Z·Z2C·C2W·W2C)만 둔다. 서버 내부 링크 대역은 Gateway가 벗겨서 넘긴다.
/// </summary>
public enum PacketId : ushort
{
    C2ZEcho = 1,
    C2ZChat = 2,
    C2ZMove = 3,
    C2ZMailAdd = 4,
    C2ZMailDel = 5,
    C2ZAttack = 7,
    C2ZPickup = 8,

    Z2CEcho = 1001,
    Z2CChatNotify = 1002,
    Z2CMoveNotify = 1003,
    Z2CEnterZoneNotify = 1004,
    Z2CTaskResult = 1007,
    Z2CUnitAppear = 1008,
    Z2CUnitDisappear = 1009,
    Z2CAttackNotify = 1010,
    Z2CAttackRejected = 1011,
    Z2CRespawnNotify = 1012,
    Z2CPlayerSnapshot = 1013,
    Z2CSkillNotify = 1014,
    Z2CLevelUpNotify = 1015,

    C2WLogin = 2001,
    W2CLogin = 3002,
}

/// <summary>
/// 패킷 본문을 만들고 읽는다. 서버 규약: 정수·실수는 리틀엔디언, 구조체는 <c>#pragma pack(1)</c>(패딩 없음),
/// 문자열은 길이(<c>uint16</c>, UTF-8 바이트 수) + UTF-8 바이트.
/// 읽기는 신뢰할 수 없는 바이트라 예외 대신 <c>false</c>를 돌려준다(그 패킷 하나만 버린다).
/// </summary>
public static class Packets
{
    /// <summary><c>Packet::Header</c>: bodySize(2) + id(2).</summary>
    public const int HeaderSize = 4;

    /// <summary>서버 <c>Packet::Header::MaxBodySize()</c>와 같다.</summary>
    public const int MaxBodySize = 8192;

    /// <summary>서버 <c>Common::kMaxChatBytes</c>.</summary>
    public const int MaxChatBytes = 256;

    /// <summary>
    /// C2WLogin: playerName + password + 직업(uint8). 직업은 <b>없는 이름을 새로 만들 때만</b> 쓴다(있는 계정은 그 계정의 직업).
    /// <see cref="CharacterClass.None"/>이면 서버가 만들지 않고 <see cref="ErrorText.ClassRequired"/>로 고르라고 답한다.
    /// </summary>
    public static byte[] Login(string name, string password, CharacterClass characterClass = CharacterClass.None)
    {
        var body = new List<byte>();
        AppendString(body, name);
        AppendString(body, password);
        body.Add((byte)characterClass);
        return [.. body];
    }

    /// <summary>C2ZMove: <c>Common::Position</c>(float x, float y).</summary>
    public static byte[] Move(float x, float y)
    {
        var body = new byte[8];
        BinaryPrimitives.WriteSingleLittleEndian(body, x);
        BinaryPrimitives.WriteSingleLittleEndian(body.AsSpan(4), y);
        return body;
    }

    /// <summary>C2ZAttack: 대상 unitId(int64) + 기술(uint8, skills.csv id). 대상 없는 기술(자기 둘레 원)은 대상 0.</summary>
    public static byte[] Attack(long target, byte skill)
    {
        var body = new byte[9];
        BinaryPrimitives.WriteInt64LittleEndian(body, target);
        body[8] = skill;
        return body;
    }

    /// <summary>C2ZChat: 길이 접두 문자열. 서버 상한을 넘으면 글자 단위로 잘라 깨진 UTF-8을 보내지 않는다.</summary>
    public static byte[] Chat(string text)
    {
        while (Encoding.UTF8.GetByteCount(text) > MaxChatBytes)
        {
            text = text[..^1];
        }

        var body = new List<byte>();
        AppendString(body, text);
        return [.. body];
    }

    /// <summary>C2ZEcho: data(개수 uint16 + 바이트)를 그대로 돌려받는다. 보낸 시각(tick) 8바이트를 실어 왕복 시간을 잰다.</summary>
    public static byte[] Echo(long sentTicks)
    {
        var body = new byte[2 + 8];
        BinaryPrimitives.WriteUInt16LittleEndian(body, 8);
        BinaryPrimitives.WriteInt64LittleEndian(body.AsSpan(2), sentTicks);
        return body;
    }

    /// <summary>C2ZMailAdd: 제목 + 본문 + 보관 기간(int64 초). 나에게 우편 한 통(서버 우편 테스트용 요청).</summary>
    public static byte[] MailAdd(string title, string text, long durationSec)
    {
        var body = new List<byte>();
        AppendString(body, title);
        AppendString(body, text);
        var duration = new byte[8];
        BinaryPrimitives.WriteInt64LittleEndian(duration, durationSec);
        body.AddRange(duration);
        return [.. body];
    }

    /// <summary>C2ZMailDel: mailId(int64).</summary>
    public static byte[] MailDel(long mailId)
    {
        var body = new byte[8];
        BinaryPrimitives.WriteInt64LittleEndian(body, mailId);
        return body;
    }

    /// <summary>우편 한 통(서버 <c>Common::MailInfo</c>): mailId(8) + 제목 + 본문 + 보낸 시각(8) + 만료 시각(8). 시각은 유닉스 초.</summary>
    public readonly record struct MailInfo(long MailId, string Title, string Body, long SendUt, long EndUt);

    /// <summary>가방 묶음 하나(서버 <c>Common::ItemInfo</c>): itemId(8) + 종류(2) + 개수(4).</summary>
    public readonly record struct ItemStack(long ItemId, ItemType Type, int Count);

    /// <summary>레벨·경험치(서버 <c>Common::LevelInfo</c>, 5바이트): 레벨(uint8) + 이 레벨에서 모은 경험치(int32).</summary>
    public readonly record struct LevelInfo(byte Level, int Exp)
    {
        public const int Size = 5;

        /// <summary>서버 <c>Common::kStartLevel</c>.</summary>
        public static readonly LevelInfo Start = new(1, 0);

        public static bool TryRead(ReadOnlySpan<byte> body, ref int offset, out LevelInfo level)
        {
            level = default;
            if (body.Length - offset < Size)
            {
                return false;
            }

            level = new LevelInfo(body[offset], BinaryPrimitives.ReadInt32LittleEndian(body[(offset + 1)..]));
            offset += Size;
            return true;
        }
    }

    /// <summary>
    /// Z2CPlayerSnapshot: 레벨·경험치(<see cref="LevelInfo"/>) + 재화 목록(개수 uint16 + [종류(1) + 잔액(8)]) + 가방(개수 uint16 + ItemStack)
    /// + 존이 가진 우편 수(uint16, 존이 자르기 전) + 우편 목록(개수 uint16 + MailInfo, 최신부터). 존에 들어갈 때마다 오므로 받으면 통째로 덮는다.
    /// </summary>
    public static bool TryReadPlayerSnapshot(ReadOnlySpan<byte> body, out LevelInfo level, out long gold, out List<ItemStack> items,
        out int totalMails, out List<MailInfo> mails)
    {
        gold = 0;
        items = [];
        totalMails = 0;
        mails = [];
        var offset = 0;

        if (!LevelInfo.TryRead(body, ref offset, out level) || !TryReadCount(body, ref offset, out var currencyCount))
        {
            return false;
        }

        for (var index = 0; index < currencyCount; index++)
        {
            if (body.Length - offset < 9)
            {
                return false;
            }

            if (body[offset] == 1)   // ECurrencyType::Gold
            {
                gold = BinaryPrimitives.ReadInt64LittleEndian(body[(offset + 1)..]);
            }

            offset += 9;
        }

        if (!TryReadCount(body, ref offset, out var itemCount))
        {
            return false;
        }

        for (var index = 0; index < itemCount; index++)
        {
            if (body.Length - offset < 14)
            {
                return false;
            }

            items.Add(new ItemStack(BinaryPrimitives.ReadInt64LittleEndian(body[offset..]),
                (ItemType)BinaryPrimitives.ReadUInt16LittleEndian(body[(offset + 8)..]),
                BinaryPrimitives.ReadInt32LittleEndian(body[(offset + 10)..])));
            offset += 14;
        }

        if (!TryReadCount(body, ref offset, out totalMails) || !TryReadCount(body, ref offset, out var mailCount))
        {
            return false;
        }

        for (var index = 0; index < mailCount; index++)
        {
            if (!TryReadMail(body, ref offset, out var mail))
            {
                return false;
            }

            mails.Add(mail);
        }

        return true;
    }

    /// <summary>MailInfo 하나를 읽는다(스냅샷과 우편 태스크 본문이 같은 모양).</summary>
    public static bool TryReadMail(ReadOnlySpan<byte> body, ref int offset, out MailInfo mail)
    {
        mail = default;
        if (body.Length - offset < 8)
        {
            return false;
        }

        var mailId = BinaryPrimitives.ReadInt64LittleEndian(body[offset..]);
        offset += 8;
        if (!TryReadString(body, ref offset, out var title) || !TryReadString(body, ref offset, out var text) || body.Length - offset < 16)
        {
            return false;
        }

        var sendUt = BinaryPrimitives.ReadInt64LittleEndian(body[offset..]);
        var endUt = BinaryPrimitives.ReadInt64LittleEndian(body[(offset + 8)..]);
        offset += 16;
        mail = new MailInfo(mailId, title, text, sendUt, endUt);
        return true;
    }

    private static bool TryReadCount(ReadOnlySpan<byte> body, ref int offset, out int count)
    {
        count = 0;
        if (body.Length - offset < 2)
        {
            return false;
        }

        count = BinaryPrimitives.ReadUInt16LittleEndian(body[offset..]);
        offset += 2;
        return true;
    }

    /// <summary>W2CLogin: errorCode(int32) + playerId(int64) + playerName + 직업(uint8, 실패면 0) + 레벨·경험치(<see cref="LevelInfo"/>, 실패면 1·0).</summary>
    public static bool TryReadLoginResult(ReadOnlySpan<byte> body, out int errorCode, out long playerId, out string name,
        out CharacterClass characterClass) => TryReadLoginResult(body, out errorCode, out playerId, out name, out characterClass, out _);

    public static bool TryReadLoginResult(ReadOnlySpan<byte> body, out int errorCode, out long playerId, out string name,
        out CharacterClass characterClass, out LevelInfo level)
    {
        errorCode = 0;
        playerId = 0;
        name = string.Empty;
        characterClass = CharacterClass.None;
        level = default;
        if (body.Length < 12)
        {
            return false;
        }

        errorCode = BinaryPrimitives.ReadInt32LittleEndian(body);
        playerId = BinaryPrimitives.ReadInt64LittleEndian(body[4..]);
        var offset = 12;
        if (!TryReadString(body, ref offset, out name) || offset >= body.Length)
        {
            return false;
        }

        characterClass = (CharacterClass)body[offset];
        offset += 1;
        return LevelInfo.TryRead(body, ref offset, out level);
    }

    /// <summary>Z2CEnterZoneNotify: playerId(int64) + zoneId(uint32) = 12바이트.</summary>
    public static bool TryReadEnterZone(ReadOnlySpan<byte> body, out long playerId, out uint zoneId)
    {
        playerId = 0;
        zoneId = 0;
        if (body.Length < 12)
        {
            return false;
        }

        playerId = BinaryPrimitives.ReadInt64LittleEndian(body);
        zoneId = BinaryPrimitives.ReadUInt32LittleEndian(body[8..]);
        return true;
    }

    /// <summary>유닛 하나의 확정된 위치(서버 <c>Common::UnitMove</c>, 16바이트).</summary>
    public readonly record struct UnitMove(long UnitId, float X, float Y);

    /// <summary>
    /// Z2CMoveNotify: 개수(uint16) + [unitId(int64) + Position] 목록. 서버가 존 틱마다 받는 사람별로 시야 안
    /// 이동을 한 통에 모은다. 플레이어의 unitId는 playerId와 같아서 내 것인지는 입장 통지의 playerId와 비교한다
    /// (내 이동 확인도 여기 섞여 온다). 몬스터도 같은 통지로 움직인다.
    /// </summary>
    public static bool TryReadMoves(ReadOnlySpan<byte> body, out List<UnitMove> moves)
    {
        const int entrySize = 16;
        moves = [];
        if (body.Length < 2)
        {
            return false;
        }

        var count = BinaryPrimitives.ReadUInt16LittleEndian(body);
        if (body.Length < 2 + (count * entrySize))
        {
            return false;
        }

        for (var index = 0; index < count; index++)
        {
            var entry = body.Slice(2 + (index * entrySize), entrySize);
            var x = BinaryPrimitives.ReadSingleLittleEndian(entry[8..]);
            var y = BinaryPrimitives.ReadSingleLittleEndian(entry[12..]);
            if (!float.IsFinite(x) || !float.IsFinite(y))
            {
                return false;
            }

            moves.Add(new UnitMove(BinaryPrimitives.ReadInt64LittleEndian(entry), x, y));
        }

        return true;
    }

    /// <summary>시야에 들어온 유닛 하나(서버 <c>Common::UnitAppearInfo</c>, 27바이트).</summary>
    /// <param name="Variant">종류 안의 모습. 몬스터는 monsters.csv 의 id(<see cref="GameClient.Game.MonsterLook"/>),
    /// 플레이어는 직업(<see cref="CharacterClass"/>, classes.csv 의 id), 룻은 <see cref="ItemType"/>(0 = 골드).</param>
    /// <param name="Level">플레이어의 레벨(머리 위 "이름 [직업] Lv N"). 몬스터·룻은 0.</param>
    public readonly record struct UnitInfo(long UnitId, UnitKind Kind, byte Variant, float X, float Y, int Hp, int MaxHp, byte Level);

    /// <summary>Z2CUnitAppear: 개수(uint16) + UnitInfo 목록.</summary>
    public static bool TryReadUnitAppear(ReadOnlySpan<byte> body, out List<UnitInfo> units)
    {
        const int entrySize = 27;
        units = [];
        if (body.Length < 2)
        {
            return false;
        }

        var count = BinaryPrimitives.ReadUInt16LittleEndian(body);
        if (body.Length < 2 + (count * entrySize))
        {
            return false;
        }

        for (var index = 0; index < count; index++)
        {
            var entry = body.Slice(2 + (index * entrySize), entrySize);
            var x = BinaryPrimitives.ReadSingleLittleEndian(entry[10..]);
            var y = BinaryPrimitives.ReadSingleLittleEndian(entry[14..]);
            if (!float.IsFinite(x) || !float.IsFinite(y))
            {
                return false;
            }

            units.Add(new UnitInfo(BinaryPrimitives.ReadInt64LittleEndian(entry), (UnitKind)entry[8], entry[9], x, y,
                BinaryPrimitives.ReadInt32LittleEndian(entry[18..]), BinaryPrimitives.ReadInt32LittleEndian(entry[22..]), entry[26]));
        }

        return true;
    }

    /// <summary>Z2CUnitDisappear: 개수(uint16) + unitId(int64) 목록.</summary>
    public static bool TryReadUnitDisappear(ReadOnlySpan<byte> body, out List<long> unitIds)
    {
        unitIds = [];
        if (body.Length < 2)
        {
            return false;
        }

        var count = BinaryPrimitives.ReadUInt16LittleEndian(body);
        if (body.Length < 2 + (count * 8))
        {
            return false;
        }

        for (var index = 0; index < count; index++)
        {
            unitIds.Add(BinaryPrimitives.ReadInt64LittleEndian(body[(2 + (index * 8))..]));
        }

        return true;
    }

    /// <summary>Z2CAttackNotify: attacker(8) + target(8) + skill(1) + damage(4) + targetHp(4) = 25바이트.</summary>
    public static bool TryReadAttack(ReadOnlySpan<byte> body, out long attacker, out long target, out int damage, out int targetHp)
    {
        attacker = target = 0;
        damage = targetHp = 0;
        if (body.Length < 25)
        {
            return false;
        }

        attacker = BinaryPrimitives.ReadInt64LittleEndian(body);
        target = BinaryPrimitives.ReadInt64LittleEndian(body[8..]);
        damage = BinaryPrimitives.ReadInt32LittleEndian(body[17..]);
        targetHp = BinaryPrimitives.ReadInt32LittleEndian(body[21..]);
        return true;
    }

    /// <summary>
    /// Z2CAttackNotify 뒤의 16바이트: 서버가 사거리 판정에 쓴 공격자·대상 위치(float x, y 둘). 경계 너머 대상이면 대상 위치는
    /// 서버가 본 고스트 위치다. 화면 위치와 나란히 그려 "서버는 어디서 맞았다고 봤나"를 본다. 옛 서버(25바이트)면 false.
    /// </summary>
    public static bool TryReadAttackPositions(ReadOnlySpan<byte> body, out byte skill, out (float X, float Y) attackerAt, out (float X, float Y) targetAt)
    {
        skill = 0;
        attackerAt = targetAt = default;
        if (body.Length < 41)
        {
            return false;
        }

        skill = body[16];
        attackerAt = (BinaryPrimitives.ReadSingleLittleEndian(body[25..]), BinaryPrimitives.ReadSingleLittleEndian(body[29..]));
        targetAt = (BinaryPrimitives.ReadSingleLittleEndian(body[33..]), BinaryPrimitives.ReadSingleLittleEndian(body[37..]));
        return true;
    }

    /// <summary>
    /// Z2CSkillNotify: caster(8) + target(8) + skill(1) + phase(1) + durationMs(4) + casterAt(8) + aimAt(8) = 38바이트.
    /// 시전 시작·취소, 투사체 출발을 시전자 둘레에 알린다(판정 결과는 평소 Z2CAttackNotify).
    /// </summary>
    public static bool TryReadSkillNotify(ReadOnlySpan<byte> body, out SkillNotify notify)
    {
        notify = default;
        if (body.Length < 38)
        {
            return false;
        }

        notify = new SkillNotify(
            BinaryPrimitives.ReadInt64LittleEndian(body), BinaryPrimitives.ReadInt64LittleEndian(body[8..]), body[16], (SkillPhase)body[17],
            BinaryPrimitives.ReadInt32LittleEndian(body[18..]),
            (BinaryPrimitives.ReadSingleLittleEndian(body[22..]), BinaryPrimitives.ReadSingleLittleEndian(body[26..])),
            (BinaryPrimitives.ReadSingleLittleEndian(body[30..]), BinaryPrimitives.ReadSingleLittleEndian(body[34..])));
        return true;
    }

    /// <summary><see cref="TryReadSkillNotify"/>가 읽은 값. Target 0 = 대상 없는 기술(자기 둘레 원).</summary>
    public readonly record struct SkillNotify(
        long Caster, long Target, byte Skill, SkillPhase Phase, int DurationMs, (float X, float Y) CasterAt, (float X, float Y) AimAt);

    /// <summary>Z2CAttackRejected: target(8) + skill(1) + reason(1).</summary>
    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out byte reason) => TryReadAttackRejected(body, out _, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out long target, out byte reason) =>
        TryReadAttackRejected(body, out target, out _, out reason);

    public static bool TryReadAttackRejected(ReadOnlySpan<byte> body, out long target, out byte skill, out byte reason)
    {
        var ok = body.Length >= 10;
        target = ok ? BinaryPrimitives.ReadInt64LittleEndian(body) : 0;
        skill = ok ? body[8] : (byte)0;
        reason = ok ? body[9] : (byte)0;
        return ok;
    }

    /// <summary>C2ZPickup: 룻 unitId(int64). 결과는 Z2CTaskResult로 온다.</summary>
    public static byte[] Pickup(long loot)
    {
        var body = new byte[8];
        BinaryPrimitives.WriteInt64LittleEndian(body, loot);
        return body;
    }

    /// <summary>UnitOfWork 태스크 하나(서버 <c>Common::TaskRecord</c>): 종류(uint16) + 본문(개수 uint16 + 바이트).</summary>
    public readonly record struct TaskRecord(ushort Kind, byte[] Payload);

    /// <summary>
    /// Z2CTaskResult: errorCode(int32) + requestPacketId(uint16) + requestId(int64) + 태스크 목록(개수 uint16 + TaskRecord...).
    /// 성공이면 서버가 적용한 변경이 그대로 오고, 실패면 오류 코드만 오고 목록은 빈다.
    /// </summary>
    public static bool TryReadTaskResult(ReadOnlySpan<byte> body, out int errorCode, out ushort requestPacketId, out List<TaskRecord> tasks)
    {
        errorCode = 0;
        requestPacketId = 0;
        tasks = [];
        if (body.Length < 16)
        {
            return false;
        }

        errorCode = BinaryPrimitives.ReadInt32LittleEndian(body);
        requestPacketId = BinaryPrimitives.ReadUInt16LittleEndian(body[4..]);
        var count = BinaryPrimitives.ReadUInt16LittleEndian(body[14..]);
        var offset = 16;
        for (var index = 0; index < count; index++)
        {
            if (body.Length < offset + 4)
            {
                return false;
            }

            var kind = BinaryPrimitives.ReadUInt16LittleEndian(body[offset..]);
            var length = BinaryPrimitives.ReadUInt16LittleEndian(body[(offset + 2)..]);
            offset += 4;
            if (body.Length < offset + length)
            {
                return false;
            }

            tasks.Add(new TaskRecord(kind, body.Slice(offset, length).ToArray()));
            offset += length;
        }

        return true;
    }

    /// <summary>
    /// Z2CLevelUpNotify: unitId(8) + 레벨(1) + hp(4) + maxHp(4) = 17바이트. 레벨이 오른 사람 둘레(나 포함)에 온다. hp·maxHp 는 오른 뒤 값
    /// (살아 있으면 가득, 쓰러져 있으면 hp 0). 내 경험치·레벨 숫자의 정답은 같은 일의 Z2CTaskResult(<see cref="TaskKinds.LevelUpdate"/>)다.
    /// </summary>
    public static bool TryReadLevelUp(ReadOnlySpan<byte> body, out long unitId, out byte level, out int hp, out int maxHp)
    {
        var ok = body.Length >= 17;
        unitId = ok ? BinaryPrimitives.ReadInt64LittleEndian(body) : 0;
        level = ok ? body[8] : (byte)0;
        hp = ok ? BinaryPrimitives.ReadInt32LittleEndian(body[9..]) : 0;
        maxHp = ok ? BinaryPrimitives.ReadInt32LittleEndian(body[13..]) : 0;
        return ok;
    }

    /// <summary>Z2CRespawnNotify: unitId(8) + Position(8) + hp(4) = 20바이트.</summary>
    public static bool TryReadRespawn(ReadOnlySpan<byte> body, out long unitId, out float x, out float y, out int hp)
    {
        unitId = 0;
        x = y = 0;
        hp = 0;
        if (body.Length < 20)
        {
            return false;
        }

        unitId = BinaryPrimitives.ReadInt64LittleEndian(body);
        x = BinaryPrimitives.ReadSingleLittleEndian(body[8..]);
        y = BinaryPrimitives.ReadSingleLittleEndian(body[12..]);
        hp = BinaryPrimitives.ReadInt32LittleEndian(body[16..]);
        return float.IsFinite(x) && float.IsFinite(y);
    }

    /// <summary>Z2CChatNotify: senderPlayerId(int64) + 메시지.</summary>
    public static bool TryReadChat(ReadOnlySpan<byte> body, out long sender, out string text)
    {
        sender = 0;
        text = string.Empty;
        if (body.Length < 8)
        {
            return false;
        }

        sender = BinaryPrimitives.ReadInt64LittleEndian(body);
        var offset = 8;
        return TryReadString(body, ref offset, out text);
    }

    /// <summary>Z2CEcho: 보낸 data 그대로(개수 uint16 + 바이트).</summary>
    public static bool TryReadEcho(ReadOnlySpan<byte> body, out long sentTicks)
    {
        sentTicks = 0;
        if (body.Length < 2 + 8 || BinaryPrimitives.ReadUInt16LittleEndian(body) != 8)
        {
            return false;
        }

        sentTicks = BinaryPrimitives.ReadInt64LittleEndian(body[2..]);
        return true;
    }

    private static void AppendString(List<byte> body, string text)
    {
        var bytes = Encoding.UTF8.GetBytes(text);
        body.Add((byte)(bytes.Length & 0xFF));
        body.Add((byte)(bytes.Length >> 8));
        body.AddRange(bytes);
    }

    private static bool TryReadString(ReadOnlySpan<byte> body, ref int offset, out string text)
    {
        text = string.Empty;
        if (body.Length - offset < 2)
        {
            return false;
        }

        var length = BinaryPrimitives.ReadUInt16LittleEndian(body[offset..]);
        offset += 2;
        if (body.Length - offset < length)
        {
            return false;
        }

        text = Encoding.UTF8.GetString(body.Slice(offset, length));
        offset += length;
        return true;
    }
}

/// <summary>서버 <c>Common::EUnitKind</c>.</summary>
public enum UnitKind : byte
{
    Player = 0,
    Monster = 1,
    Loot = 2,
}

/// <summary>서버 <c>Common::EItemType</c>. 룻의 variant 0은 골드다.</summary>
public enum ItemType : ushort
{
    None = 0,
    Feather = 1,
    Fur = 2,
    Claw = 3,
}

/// <summary>
/// UnitOfWork 태스크 해석. 종류 값은 서버 <c>Common::ETaskType</c>(상위 8비트 카테고리 + 하위 8비트 세부 동작)과 같다.
/// 본문 배치는 서버 <c>ZoneUnitOfWork::MakeTaskRecords</c>와 같아야 한다.
/// </summary>
public static class TaskKinds
{
    public const ushort MailAdd = 0x0101;
    public const ushort MailDel = 0x0102;
    public const ushort CurrencyUpdate = 0x0201;

    /// <summary>우편 추가(New)·삭제(Prev): MailInfo 하나 전체.</summary>
    public static bool TryReadMail(ReadOnlySpan<byte> payload, out Packets.MailInfo mail)
    {
        var offset = 0;
        return Packets.TryReadMail(payload, ref offset, out mail);
    }
    public const ushort ItemAdd = 0x0301;
    public const ushort ItemCount = 0x0302;
    public const ushort LevelUpdate = 0x0401;

    /// <summary>레벨·경험치 갱신: 새 값(<see cref="Packets.LevelInfo"/>) + 이전 값. 처치 경험치로 서버가 스스로 연 일(요청 번호 0)이다.</summary>
    public static bool TryReadLevel(ReadOnlySpan<byte> payload, out Packets.LevelInfo level, out Packets.LevelInfo previous)
    {
        var offset = 0;
        previous = default;
        return Packets.LevelInfo.TryRead(payload, ref offset, out level) && Packets.LevelInfo.TryRead(payload, ref offset, out previous);
    }

    /// <summary>재화 갱신: 종류(1) + 새 값(8) + 이전 값(8). 골드만 본다.</summary>
    public static bool TryReadGold(ReadOnlySpan<byte> payload, out long gold, out long previous)
    {
        var ok = payload.Length >= 17 && payload[0] == 1;
        gold = ok ? BinaryPrimitives.ReadInt64LittleEndian(payload[1..]) : 0;
        previous = ok ? BinaryPrimitives.ReadInt64LittleEndian(payload[9..]) : 0;
        return ok;
    }

    /// <summary>새 묶음: itemId(8) + 종류(2) + 개수(4).</summary>
    public static bool TryReadItemAdd(ReadOnlySpan<byte> payload, out long itemId, out ItemType type, out int count)
    {
        var ok = payload.Length >= 14;
        itemId = ok ? BinaryPrimitives.ReadInt64LittleEndian(payload) : 0;
        type = ok ? (ItemType)BinaryPrimitives.ReadUInt16LittleEndian(payload[8..]) : ItemType.None;
        count = ok ? BinaryPrimitives.ReadInt32LittleEndian(payload[10..]) : 0;
        return ok;
    }

    /// <summary>개수 변경: itemId(8) + 종류(2) + 새 개수(4) + 이전 개수(4).</summary>
    public static bool TryReadItemCount(ReadOnlySpan<byte> payload, out long itemId, out ItemType type, out int count)
    {
        var ok = payload.Length >= 18;
        itemId = ok ? BinaryPrimitives.ReadInt64LittleEndian(payload) : 0;
        type = ok ? (ItemType)BinaryPrimitives.ReadUInt16LittleEndian(payload[8..]) : ItemType.None;
        count = ok ? BinaryPrimitives.ReadInt32LittleEndian(payload[10..]) : 0;
        return ok;
    }
}

/// <summary>서버 <c>Common::kPickupRange</c>.</summary>
public static class Pickup
{
    public const float Range = 3f;
}

/// <summary>
/// 전투 상수. 기술 수치(모양·사거리·시전·쿨다운·피해)는 skills.csv 에 있다(<see cref="SkillSpec"/>, 서버와 같은 파일).
/// </summary>
public static class Skills
{
    /// <summary>서버 <c>Common::kGhostRangeSlack</c>. 경계 너머(다른 존) 대상은 사거리에 이만큼 더해 판정한다.</summary>
    public const float GhostRangeSlack = 3f;

    /// <summary>서버 <c>Common::kClientLagSlack</c>(최대 이동 속도 30 x 50ms). 플레이어 공격은 사거리·모양에 이만큼 더해 판정한다.</summary>
    public const float ClientLagSlack = ClassTable.MaxMoveSpeed * 0.05f;

    /// <summary>서버 <c>Common::kCastMoveTolerance</c>. 시전 중 이보다 많이 움직이면 서버가 시전을 취소한다.</summary>
    public const float CastMoveTolerance = 0.25f;
}

/// <summary>서버 <c>Common::EErrorCode</c> 중 로그인에 쓰는 값의 설명.</summary>
public static class ErrorText
{
    /// <summary>서버 <c>LoginClassRequired</c>: 없는 이름이라 새로 만든다 -- 직업을 골라 같은 요청을 다시 보낸다(실패가 아니다).</summary>
    public const int ClassRequired = 307;

    public static string Describe(int code) => code switch
    {
        0 => "성공",
        1 => "본문 파싱 실패",
        300 => "이름과 비밀번호를 확인하세요(비었거나 너무 깁니다)",
        301 => "비밀번호가 다릅니다",
        302 => "서버가 DB에 접근하지 못했습니다",
        303 => "이미 로그인한 연결입니다",
        304 => "입장할 존 서버가 아직 붙지 않았습니다",
        305 => "앞선 로그인을 처리하는 중입니다",
        306 => "같은 계정의 앞선 접속이 아직 나가는 중입니다. 잠시 뒤 다시 시도하세요",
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
public static class ZoneLayout
{
    /// <summary>서버 <c>AoiGrid::kCellSize</c>. 한 변은 이 배수여야 시야 칸이 존 경계에서 잘리지 않는다.</summary>
    public const float AoiCellSize = 25.0f;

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
