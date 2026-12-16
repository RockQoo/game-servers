// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-zone.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class Packets
{
    public readonly partial record struct Position(float X, float Y) : IPacketData<Position>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteSingle(X);
            writer.WriteSingle(Y);
        }

        public static Position Read(ref PacketReader reader)
        {
            var v0 = reader.ReadSingle();
            var v1 = reader.ReadSingle();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Position value) => Packets.TryRead(body, out value);
    }

    /// <summary>길이 1 인 방향(월드 x·y). 위치(Position)와 섞어 쓰지 않게 따로 둔다.</summary>
    public readonly partial record struct Direction(float X, float Y) : IPacketData<Direction>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteSingle(X);
            writer.WriteSingle(Y);
        }

        public static Direction Read(ref PacketReader reader)
        {
            var v0 = reader.ReadSingle();
            var v1 = reader.ReadSingle();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Direction value) => Packets.TryRead(body, out value);
    }

    /// <summary>유닛 하나의 확정된 위치(와이어 16바이트).</summary>
    public readonly partial record struct UnitMove(long UnitId, Packets.Position Position) : IPacketData<UnitMove>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 16;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(UnitId);
            Position.Write(ref writer);
        }

        public static UnitMove Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = Packets.Position.Read(ref reader);
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out UnitMove value) => Packets.TryRead(body, out value);
    }

    /// <summary>시야에 들어온 유닛 하나. 처음 보는 유닛을 그리는 데 필요한 것 전부다(와이어 29바이트).</summary>
    /// <param name="Variant">종류 안의 모양. 몬스터는 MonsterTemplateId(monsters.csv id), 플레이어는 직업(ECharacterClass, classes.csv id -- 머리 위 이름 옆 직업 표시), 룻은 아이템 번호(items.csv id, 그래서 아이템 id 는 255 까지, 0 = 골드)</param>
    /// <param name="Level">플레이어 레벨(머리 위 "Lv N", Docs/levels.html). 몬스터·룻은 0(그리지 않는다)</param>
    /// <param name="BotKind">서버 봇이 조종하는 플레이어면 그 종류(Docs/offline-mode.html). 사람·몬스터·룻은 None</param>
    /// <param name="BotState">그 봇이 마지막으로 알린 상태(나중에 시야에 들어온 사람도 머리 위 표시를 바로 그리게). 봇이 아니면 None</param>
    public readonly partial record struct UnitInfo(long UnitId, UnitKind Kind, byte Variant, Packets.Position Position, int Hp, int MaxHp, byte Level, BotKind BotKind, BotState BotState) : IPacketData<UnitInfo>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 29;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(UnitId);
            writer.WriteByte((byte)Kind);
            writer.WriteByte(Variant);
            Position.Write(ref writer);
            writer.WriteInt32(Hp);
            writer.WriteInt32(MaxHp);
            writer.WriteByte(Level);
            writer.WriteByte((byte)BotKind);
            writer.WriteByte((byte)BotState);
        }

        public static UnitInfo Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = (UnitKind)reader.ReadByte();
            var v2 = reader.ReadByte();
            var v3 = Packets.Position.Read(ref reader);
            var v4 = reader.ReadInt32();
            var v5 = reader.ReadInt32();
            var v6 = reader.ReadByte();
            var v7 = (BotKind)reader.ReadByte();
            var v8 = (BotState)reader.ReadByte();
            return new(v0, v1, v2, v3, v4, v5, v6, v7, v8);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out UnitInfo value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 왕복 확인용. data 는 **해석하지 않는 바이트**다(개수 uint16 + 바이트) -- 받은 것을 그대로 되돌려
    /// 보내는 것이 이 패킷의 전부라, 문자열로 규정하지 않는다.
    /// </summary>
    public readonly partial record struct C2ZEcho(byte[] Data) : IPacketData<C2ZEcho>
    {
        public const PacketId Id = PacketId.C2ZEcho;

        public int GetWireSize() => 2 + (Data?.Length ?? 0);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteBytes(Data);
        }

        public static C2ZEcho Read(ref PacketReader reader)
        {
            var v0 = reader.ReadBytes();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZEcho value) => Packets.TryRead(body, out value);
    }

    /// <summary>길이 상한·UTF-8 은 핸들러가 본다(PlayerStreamHandler::HandleChat).</summary>
    public readonly partial record struct C2ZChat(string Message) : IPacketData<C2ZChat>
    {
        public const PacketId Id = PacketId.C2ZChat;

        public int GetWireSize() => PacketWriter.SizeOf(Message);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteString(Message);
        }

        public static C2ZChat Read(ref PacketReader reader)
        {
            var v0 = reader.ReadString();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZChat value) => Packets.TryRead(body, out value);
    }

    public readonly partial record struct C2ZMove(Packets.Position Move) : IPacketData<C2ZMove>
    {
        public const PacketId Id = PacketId.C2ZMove;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            Move.Write(ref writer);
        }

        public static C2ZMove Read(ref PacketReader reader)
        {
            var v0 = Packets.Position.Read(ref reader);
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZMove value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 회피 이동. 클라이언트는 보내는 즉시 도착 좌표로 옮기고 다음 이동부터 그 자리에서 잰다(같은 연결이라 앞서 보낸 이동이 먼저 처리된다).
    /// 받으면 서버가 DodgeInvulnMs 동안 피해를 받지 않는다(판정 시각 기준). 거절이면 Z2CMoveCorrect 로 되돌린다.
    /// </summary>
    public readonly partial record struct C2ZDodge(Packets.Position To) : IPacketData<C2ZDodge>
    {
        public const PacketId Id = PacketId.C2ZDodge;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            To.Write(ref writer);
        }

        public static C2ZDodge Read(ref PacketReader reader)
        {
            var v0 = Packets.Position.Read(ref reader);
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZDodge value) => Packets.TryRead(body, out value);
    }

    /// <summary>우편 요청. 길이 상한·UTF-8 은 핸들러(PlayerMail)가 보고 MailTextTooLong / MailInvalidText 로 답한다.</summary>
    public readonly partial record struct C2ZMailAdd(string Title, string Body, long DurationSec) : IPacketData<C2ZMailAdd>
    {
        public const PacketId Id = PacketId.C2ZMailAdd;

        public int GetWireSize() => 8 + PacketWriter.SizeOf(Title) + PacketWriter.SizeOf(Body);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteString(Title);
            writer.WriteString(Body);
            writer.WriteInt64(DurationSec);
        }

        public static C2ZMailAdd Read(ref PacketReader reader)
        {
            var v0 = reader.ReadString();
            var v1 = reader.ReadString();
            var v2 = reader.ReadInt64();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZMailAdd value) => Packets.TryRead(body, out value);
    }

    /// <param name="MailId">int64 하나를 감싼 값이라 와이어에서도 8바이트 그대로다</param>
    public readonly partial record struct C2ZMailDel(long MailId) : IPacketData<C2ZMailDel>
    {
        public const PacketId Id = PacketId.C2ZMailDel;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(MailId);
        }

        public static C2ZMailDel Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZMailDel value) => Packets.TryRead(body, out value);
    }

    public readonly partial record struct C2ZMailBuy(string Title, string Body, long DurationSec, long Price) : IPacketData<C2ZMailBuy>
    {
        public const PacketId Id = PacketId.C2ZMailBuy;

        public int GetWireSize() => 16 + PacketWriter.SizeOf(Title) + PacketWriter.SizeOf(Body);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteString(Title);
            writer.WriteString(Body);
            writer.WriteInt64(DurationSec);
            writer.WriteInt64(Price);
        }

        public static C2ZMailBuy Read(ref PacketReader reader)
        {
            var v0 = reader.ReadString();
            var v1 = reader.ReadString();
            var v2 = reader.ReadInt64();
            var v3 = reader.ReadInt64();
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZMailBuy value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 공격 요청. 기술 번호가 표에 있는지는 형식이 아니라 내용이라 핸들러가 본다(EAttackReject). 대상 없는 기술(자기 둘레 원)은 대상 0.
    /// 대상이 0 이어도 부채꼴·직선·원(대상 자리) 기술은 aimDir 쪽으로 나간다(원은 그쪽으로 range 만큼 앞). 한 대상(single)은 대상이 있어야 한다.
    /// </summary>
    /// <param name="AimDir">캐릭터가 보는 방향(길이 1, Skills.AimDirectionTolerance 안). 늘 채운다 -- 틀리면 BadAim. 대상이 있으면 서버는 지금처럼 대상 자리로 조준하고 이 값은 대상이 없을 때만 쓴다. 조준점이 아니라 방향인 까닭: 서버는 자기가 아는 시전자 위치에서 재므로 클라이언트 위치와 조금 달라도 방향이 그대로다</param>
    public readonly partial record struct C2ZAttack(long Target, byte Skill, Packets.Direction AimDir) : IPacketData<C2ZAttack>
    {
        public const PacketId Id = PacketId.C2ZAttack;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 17;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(Target);
            writer.WriteByte(Skill);
            AimDir.Write(ref writer);
        }

        public static C2ZAttack Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadByte();
            var v2 = Packets.Direction.Read(ref reader);
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZAttack value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 봇이 지금 하는 일이 바뀌었다(바뀔 때만 보낸다). 존은 World 가 봇으로 표시한 접속(W2ZEnterZone::botKind)이 보낸 것만 받아
    /// 저장하고 둘레에 Z2CBotStateNotify 로 알린다. 사람이 보낸 것은 버리고 Warning 을 남긴다.
    /// </summary>
    public readonly partial record struct C2ZBotState(BotState State) : IPacketData<C2ZBotState>
    {
        public const PacketId Id = PacketId.C2ZBotState;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 1;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteByte((byte)State);
        }

        public static C2ZBotState Read(ref PacketReader reader)
        {
            var v0 = (BotState)reader.ReadByte();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZBotState value) => Packets.TryRead(body, out value);
    }

    /// <summary>룻 줍기. 결과는 UnitOfWork 결과(Z2CTaskResult)로 온다 -- 성공이면 골드·아이템 태스크, 실패면 오류 코드만.</summary>
    public readonly partial record struct C2ZPickup(long Loot) : IPacketData<C2ZPickup>
    {
        public const PacketId Id = PacketId.C2ZPickup;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(Loot);
        }

        public static C2ZPickup Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZPickup value) => Packets.TryRead(body, out value);
    }

    /// <summary>Echo 응답. **요청과 id 를 공유하지 않는다**(한 id 는 한 방향) -- data 는 받은 것 그대로다.</summary>
    public readonly partial record struct Z2CEcho(byte[] Data) : IPacketData<Z2CEcho>
    {
        public const PacketId Id = PacketId.Z2CEcho;

        public int GetWireSize() => 2 + (Data?.Length ?? 0);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteBytes(Data);
        }

        public static Z2CEcho Read(ref PacketReader reader)
        {
            var v0 = reader.ReadBytes();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CEcho value) => Packets.TryRead(body, out value);
    }

    /// <summary>봇의 상태가 바뀌었다. 그 봇 둘레 Near + Far(+ 경계 너머 고스트 둘레)에 보낸다. 클라이언트는 이름표 옆에 "[오프라인] 사냥 중"처럼 그린다.</summary>
    public readonly partial record struct Z2CBotStateNotify(long UnitId, BotKind BotKind, BotState BotState) : IPacketData<Z2CBotStateNotify>
    {
        public const PacketId Id = PacketId.Z2CBotStateNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 10;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(UnitId);
            writer.WriteByte((byte)BotKind);
            writer.WriteByte((byte)BotState);
        }

        public static Z2CBotStateNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = (BotKind)reader.ReadByte();
            var v2 = (BotState)reader.ReadByte();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CBotStateNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// Mail 요청의 결과는 고정 구조체가 아니라 Z2CTaskResult(UnitOfWork 태스크 스트림)로 돌아간다 -- 응답 구조체를 콘텐츠마다
    /// 새로 만드는 대신, 클라이언트가 서버와 같은 태스크 목록을 그대로 적용하는 방식이다(task.yml 참고).
    /// </summary>
    /// <param name="PlayerId">로그인이 확정한 DB의 player_id(RUID). **재접속해도 같다.** 유닛 id 와 같아서, 클라이언트는 이동·전투·시야·채팅 통지 중 자기 것을 이 값으로 가려낸다.</param>
    public readonly partial record struct Z2CEnterZoneNotify(long PlayerId, uint ZoneId) : IPacketData<Z2CEnterZoneNotify>
    {
        public const PacketId Id = PacketId.Z2CEnterZoneNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 12;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(PlayerId);
            writer.WriteUInt32(ZoneId);
        }

        public static Z2CEnterZoneNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadUInt32();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CEnterZoneNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 이동 통지. **존 틱마다, 받는 사람마다 한 통**: 그 틱에 위치가 확정된 유닛 중 받는 사람 시야 안의 것을 모은다.
    /// 개수(uint16) + UnitMove 목록. 입력마다 보내지 않는다 -- 한 틱에 입력이 여러 번 와도 확정 위치는 하나이고,
    /// 둘레가 몰리면 "움직인 사람 x 보는 사람" 통이 "보는 사람" 통으로 준다(Docs/send-batching.html).
    /// **요청(C2ZMove)과 본문이 다르다** -- 받는 쪽은 "누가" 움직였는지 알아야 해서 유닛 id 가 붙는다. 플레이어의
    /// 유닛 id 는 playerId 와 같고(입장 통지로 자기 것을 안다), 자기 이동 확인도 이 통지로 온다. 몬스터도 같다.
    /// </summary>
    public readonly partial record struct Z2CMoveNotify(Packets.UnitMove[] Moves) : IPacketData<Z2CMoveNotify>
    {
        public const PacketId Id = PacketId.Z2CMoveNotify;
        /// <summary>한 통에 싣는 상한. 16바이트 x 256 = 4KB 로 프레임 본문 상한(1MB, limit.yml MaxFrameBodyBytes)과 릴레이 봉투 안에 들어간다.</summary>
        public const int MaxUnits = 256;

        public int GetWireSize() => 2 + ((Moves?.Length ?? 0) * 16);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteCount(Moves?.Length ?? 0);
            foreach (var item in Moves ?? Array.Empty<Packets.UnitMove>())
            {
                item.Write(ref writer);
            }
        }

        public static Z2CMoveNotify Read(ref PacketReader reader)
        {
            var v0 = new Packets.UnitMove[reader.ReadCount()];
            for (var i = 0; i < v0.Length; i++)
            {
                v0[i] = Packets.UnitMove.Read(ref reader);
            }
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CMoveNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 공격 한 번의 결과. 대상의 시야 Near(3x3)에 보내고, 죽인 한 방(targetHp 0)만 Far(5x5 테두리)까지 보낸다.
    /// attackerAt·targetAt 은 서버가 사거리 판정(1단계)에 쓴 두 위치다. 클라이언트가 자기 화면의 위치와 나란히 그려
    /// "서버는 어디서 맞았다고 봤나"를 확인한다(경계 너머 대상이면 targetAt 은 고스트 위치). 뒤에 붙여 옛 읽기도 앞 25바이트는 그대로다.
    /// 둘레 통지(묶음)라 옛 존에서 맞은 것이 존 이동 뒤 새 존 입장 HP 보다 늦게 닿을 수 있다:
    /// 받는 쪽은 target 이 나인데 zoneId 가 마지막 입장 통지의 존과 다르면 targetHp 를 내 HP 로 쓰지 않는다(Z2CHpNotify 와 같은 규칙).
    /// </summary>
    /// <param name="ZoneId">판정한 존(대상이 있는 존). 고스트로 옆 존에 넘어가도 이 값은 그대로다</param>
    /// <param name="KnockTo">이 한 방으로 대상이 밀려나거나 끌려간 자리(skills.csv knockback). 밀리지 않았으면 targetAt 과 같다. 서버는 그 자리로 바로 옮기고 클라이언트가 미끄러지게 그린다</param>
    public readonly partial record struct Z2CAttackNotify(long Attacker, long Target, byte Skill, int Damage, int TargetHp, Packets.Position AttackerAt, Packets.Position TargetAt, uint ZoneId, Packets.Position KnockTo) : IPacketData<Z2CAttackNotify>
    {
        public const PacketId Id = PacketId.Z2CAttackNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 53;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(Attacker);
            writer.WriteInt64(Target);
            writer.WriteByte(Skill);
            writer.WriteInt32(Damage);
            writer.WriteInt32(TargetHp);
            AttackerAt.Write(ref writer);
            TargetAt.Write(ref writer);
            writer.WriteUInt32(ZoneId);
            KnockTo.Write(ref writer);
        }

        public static Z2CAttackNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadInt64();
            var v2 = reader.ReadByte();
            var v3 = reader.ReadInt32();
            var v4 = reader.ReadInt32();
            var v5 = Packets.Position.Read(ref reader);
            var v6 = Packets.Position.Read(ref reader);
            var v7 = reader.ReadUInt32();
            var v8 = Packets.Position.Read(ref reader);
            return new(v0, v1, v2, v3, v4, v5, v6, v7, v8);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CAttackNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>공격이 받아들여지지 않았다. 공격한 사람에게만 간다.</summary>
    public readonly partial record struct Z2CAttackRejected(long Target, byte Skill, AttackReject Reason) : IPacketData<Z2CAttackRejected>
    {
        public const PacketId Id = PacketId.Z2CAttackRejected;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 10;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(Target);
            writer.WriteByte(Skill);
            writer.WriteByte((byte)Reason);
        }

        public static Z2CAttackRejected Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadByte();
            var v2 = (AttackReject)reader.ReadByte();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CAttackRejected value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 시전·투사체 통지. 결과(피해)가 나기 **전에** 둘레에 "무엇이 오는가"를 알린다(Docs/combat-sync.html). 시전자 둘레 Near(3x3)에 보내고,
    /// 시전자가 경계 띠 안이면 고스트 이벤트로 옆 존의 관찰자에게도 같은 범위로 간다. 결과는 따로 Z2CAttackNotify 로 온다.
    ///   CastStart    durationMs = 시전 시간. aimAt = 시전 시작 때 정한 조준점(원 중심 또는 부채꼴·직선 방향의 대상 위치, 대상이 없으면 보는 방향으로 range 앞)
    ///   Swing        공격 동작을 시작했다. durationMs = 첫 타격까지(skills.csv hit_times_ms 첫 값이 0 보다 클 때만). 타격마다 결과가 따로 온다
    ///   CastCancel   시전이 취소됐다(움직임·죽음·존 이동). 판정하지 않는다. 동작 중(Swing 뒤) 쓰러지거나 존을 옮겨 남은 타격을 멈춰도 온다
    ///   Launch       투사체가 떠났다. durationMs = 날아가는 시간(거리 / 속도). 닿는 틱에 판정한다
    ///   EffectStart  자기 효과(반사 처치)가 켜졌다. 대상 0, durationMs = 지속(Docs/farming.html)
    /// </summary>
    /// <param name="Target">대상 없는 기술(시전자 둘레 원)은 0</param>
    public readonly partial record struct Z2CSkillNotify(long Caster, long Target, byte Skill, SkillPhase Phase, int DurationMs, Packets.Position CasterAt, Packets.Position AimAt) : IPacketData<Z2CSkillNotify>
    {
        public const PacketId Id = PacketId.Z2CSkillNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 38;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(Caster);
            writer.WriteInt64(Target);
            writer.WriteByte(Skill);
            writer.WriteByte((byte)Phase);
            writer.WriteInt32(DurationMs);
            CasterAt.Write(ref writer);
            AimAt.Write(ref writer);
        }

        public static Z2CSkillNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadInt64();
            var v2 = reader.ReadByte();
            var v3 = (SkillPhase)reader.ReadByte();
            var v4 = reader.ReadInt32();
            var v5 = Packets.Position.Read(ref reader);
            var v6 = Packets.Position.Read(ref reader);
            return new(v0, v1, v2, v3, v4, v5, v6);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CSkillNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 죽었던 유닛이 다시 일어났다. 몬스터는 처음 자리로 돌아가므로 좌표가 같이 온다.
    /// 내 캐릭터면 내 좌표를 position 으로 바로 옮긴다: 쓰러지기 직전 보낸 이동은 서버가 지웠을 수 있고, 다음 이동은 여기서부터 잰다(Z2CMoveCorrect 와 같다).
    /// </summary>
    public readonly partial record struct Z2CRespawnNotify(long UnitId, Packets.Position Position, int Hp) : IPacketData<Z2CRespawnNotify>
    {
        public const PacketId Id = PacketId.Z2CRespawnNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 20;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(UnitId);
            Position.Write(ref writer);
            writer.WriteInt32(Hp);
        }

        public static Z2CRespawnNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = Packets.Position.Read(ref reader);
            var v2 = reader.ReadInt32();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CRespawnNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 레벨이 올랐다. 오른 사람 둘레(Near + Far)와 경계 너머 고스트 둘레에 보낸다 -- 둘레는 머리 위 "Lv N"·HP 막대를 고치고,
    /// 본인은 화면에 알린다. 본인의 경험치·레벨 숫자는 같은 일의 Z2CTaskResult(LevelUpdate 태스크)가 정답이다(이 통지는 둘레 표시용).
    /// hp·maxHp 는 오른 뒤 값이다(최대 HP 가 늘고, 살아 있으면 가득 찬다 -- LevelModel 주석).
    /// </summary>
    public readonly partial record struct Z2CLevelUpNotify(long UnitId, byte Level, int Hp, int MaxHp) : IPacketData<Z2CLevelUpNotify>
    {
        public const PacketId Id = PacketId.Z2CLevelUpNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 17;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(UnitId);
            writer.WriteByte(Level);
            writer.WriteInt32(Hp);
            writer.WriteInt32(MaxHp);
        }

        public static Z2CLevelUpNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadByte();
            var v2 = reader.ReadInt32();
            var v3 = reader.ReadInt32();
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CLevelUpNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 이동이 거절됐다(MoveValidator). 거절된 사람에게만 간다. 서버 위치는 그대로이고, 받으면 내 캐릭터를 position 으로 바로 옮긴다(보간 없음).
    /// position 은 서버가 마지막으로 받아들인 요청 좌표다 -- 다음 이동은 여기서부터 잰다.
    /// </summary>
    public readonly partial record struct Z2CMoveCorrect(Packets.Position Position, MoveReject Reason) : IPacketData<Z2CMoveCorrect>
    {
        public const PacketId Id = PacketId.Z2CMoveCorrect;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 9;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            Position.Write(ref writer);
            writer.WriteByte((byte)Reason);
        }

        public static Z2CMoveCorrect Read(ref PacketReader reader)
        {
            var v0 = Packets.Position.Read(ref reader);
            var v1 = (MoveReject)reader.ReadByte();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CMoveCorrect value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 입장 때 내 콘텐츠의 시작 상태. **존 입장 통지 바로 뒤에 한 번** 보내고, 그 뒤의 변경은 Z2CTaskResult 의 태스크로만 온다
    /// (클라이언트는 이 값 위에 태스크를 그대로 적용한다). 존을 옮길 때마다 다시 오므로 받으면 통째로 덮는다.
    /// 우편은 최신(mailId 큰 것)부터 프레임에 들어가는 만큼만 싣는다 -- 꽉 찬 우편(1180바이트)이면 888통 남짓이 한 통(1MB)의 끝이다(FitSnapshotMails).
    /// totalMails 는 **존이 들고 있는** 우편 수(여기서 자르기 전)다. World 가 입장 패킷을 만들 때 이미 프레임에 맞춰 잘라 낸 오래된
    /// 우편(FitMailsInFrame, 경고 로그)은 존에 오지 않으므로 이 수에도 들지 않는다 -- 클라이언트가 보이는 "못 받은 통 수"는 존이 한 통에
    /// 못 실은 것만이다.
    /// </summary>
    /// <param name="Level">레벨·경험치(맨 앞 5바이트). 로그인 결과(W2CLogin)에도 있지만 존을 옮길 때마다 여기서 다시 맞춘다</param>
    public readonly partial record struct Z2CPlayerSnapshot(Packets.LevelInfo Level, Packets.CurrencyInfo[] Currencies, Packets.ItemStack[] Items, ushort TotalMails, Packets.MailInfo[] Mails) : IPacketData<Z2CPlayerSnapshot>
    {
        public const PacketId Id = PacketId.Z2CPlayerSnapshot;

        public int GetWireSize() => 7 + 2 + ((Currencies?.Length ?? 0) * 9) + 2 + ((Items?.Length ?? 0) * 14) + PacketWriter.SizeOf(Mails);

        public void Write(ref PacketWriter writer)
        {
            Level.Write(ref writer);
            writer.WriteCount(Currencies?.Length ?? 0);
            foreach (var item in Currencies ?? Array.Empty<Packets.CurrencyInfo>())
            {
                item.Write(ref writer);
            }
            writer.WriteCount(Items?.Length ?? 0);
            foreach (var item in Items ?? Array.Empty<Packets.ItemStack>())
            {
                item.Write(ref writer);
            }
            writer.WriteUInt16(TotalMails);
            writer.WriteCount(Mails?.Length ?? 0);
            foreach (var item in Mails ?? Array.Empty<Packets.MailInfo>())
            {
                item.Write(ref writer);
            }
        }

        public static Z2CPlayerSnapshot Read(ref PacketReader reader)
        {
            var v0 = Packets.LevelInfo.Read(ref reader);
            var v1 = new Packets.CurrencyInfo[reader.ReadCount()];
            for (var i = 0; i < v1.Length; i++)
            {
                v1[i] = Packets.CurrencyInfo.Read(ref reader);
            }
            var v2 = new Packets.ItemStack[reader.ReadCount()];
            for (var i = 0; i < v2.Length; i++)
            {
                v2[i] = Packets.ItemStack.Read(ref reader);
            }
            var v3 = reader.ReadUInt16();
            var v4 = new Packets.MailInfo[reader.ReadCount()];
            for (var i = 0; i < v4.Length; i++)
            {
                v4[i] = Packets.MailInfo.Read(ref reader);
            }
            return new(v0, v1, v2, v3, v4);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CPlayerSnapshot value) => Packets.TryRead(body, out value);
    }

    /// <summary>시야에 들어온 유닛들. 개수(uint16) + UnitAppearInfo 목록. 입장 직후엔 둘레 전원이 한 통에 온다.</summary>
    public readonly partial record struct Z2CUnitAppear(Packets.UnitInfo[] Units) : IPacketData<Z2CUnitAppear>
    {
        public const PacketId Id = PacketId.Z2CUnitAppear;
        /// <summary>
        /// 한 통에 싣는 상한. 29바이트 x 256 = 7.4KB 로 프레임 본문 상한(1MB)과 릴레이 봉투 안에 들어간다(생성기 예산 검사, PacketFormatTest).
        /// 더 많으면 보내는 쪽이 나눠 보낸다.
        /// </summary>
        public const int MaxUnits = 256;

        public int GetWireSize() => 2 + ((Units?.Length ?? 0) * 29);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteCount(Units?.Length ?? 0);
            foreach (var item in Units ?? Array.Empty<Packets.UnitInfo>())
            {
                item.Write(ref writer);
            }
        }

        public static Z2CUnitAppear Read(ref PacketReader reader)
        {
            var v0 = new Packets.UnitInfo[reader.ReadCount()];
            for (var i = 0; i < v0.Length; i++)
            {
                v0[i] = Packets.UnitInfo.Read(ref reader);
            }
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CUnitAppear value) => Packets.TryRead(body, out value);
    }

    /// <summary>시야에서 빠진 유닛 id 들. 개수(uint16) + UnitId 목록.</summary>
    public readonly partial record struct Z2CUnitDisappear(long[] UnitIds) : IPacketData<Z2CUnitDisappear>
    {
        public const PacketId Id = PacketId.Z2CUnitDisappear;
        /// <summary>8바이트 x 512 = 4KB</summary>
        public const int MaxUnits = 512;

        public int GetWireSize() => 2 + ((UnitIds?.Length ?? 0) * 8);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteCount(UnitIds?.Length ?? 0);
            foreach (var item in UnitIds ?? Array.Empty<long>())
            {
                writer.WriteInt64(item);
            }
        }

        public static Z2CUnitDisappear Read(ref PacketReader reader)
        {
            var v0 = new long[reader.ReadCount()];
            for (var i = 0; i < v0.Length; i++)
            {
                v0[i] = reader.ReadInt64();
            }
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CUnitDisappear value) => Packets.TryRead(body, out value);
    }

    /// <summary>채팅 통지. 보낸 사람(playerId) + 길이 접두 문자열.</summary>
    public readonly partial record struct Z2CChatNotify(long SenderPlayerId, string Message) : IPacketData<Z2CChatNotify>
    {
        public const PacketId Id = PacketId.Z2CChatNotify;

        public int GetWireSize() => 8 + PacketWriter.SizeOf(Message);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(SenderPlayerId);
            writer.WriteString(Message);
        }

        public static Z2CChatNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadString();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CChatNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// UnitOfWork 하나의 결말. 성공이면 적용된 태스크 목록이, 실패면 에러 코드만 실린다.
    ///
    /// **requestId 가 태스크 목록 "밖"에 있는 이유**: 실패하면 스트림이 비어서, 안에 넣으면
    /// 클라이언트가 실패한 요청을 짝지을 수 없다. 성공/실패 어느 쪽이든 헤더 자리에 실린다.
    ///
    /// 콘텐츠마다 Ack 패킷을 따로 만들지 않는 자리다 -- 받는 쪽은 같은 태스크 목록을 자기
    /// 메모리에 적용해서 서버와 동기화한다.
    /// </summary>
    public readonly partial record struct Z2CTaskResult(int ErrorCode, ushort RequestPacketId, long RequestId, Packets.TaskRecord[] Tasks) : IPacketData<Z2CTaskResult>
    {
        public const PacketId Id = PacketId.Z2CTaskResult;

        public int GetWireSize() => 14 + PacketWriter.SizeOf(Tasks);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt32(ErrorCode);
            writer.WriteUInt16(RequestPacketId);
            writer.WriteInt64(RequestId);
            writer.WriteCount(Tasks?.Length ?? 0);
            foreach (var item in Tasks ?? Array.Empty<Packets.TaskRecord>())
            {
                item.Write(ref writer);
            }
        }

        public static Z2CTaskResult Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt32();
            var v1 = reader.ReadUInt16();
            var v2 = reader.ReadInt64();
            var v3 = new Packets.TaskRecord[reader.ReadCount()];
            for (var i = 0; i < v3.Length; i++)
            {
                v3[i] = Packets.TaskRecord.Read(ref reader);
            }
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CTaskResult value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// HP 가 전투 밖의 이유로 바뀌었다(자연 회복·물약, Docs/npc-shop.html). 그 사람 둘레(Near, 본인 포함)에 보낸다 -- 머리 위 HP 막대.
    /// 피해는 Z2CAttackNotify 의 targetHp, 부활은 Z2CRespawnNotify 가 알린다.
    /// 둘레 통지(묶음)라 같은 요청의 결과 패킷보다 늦게 닿을 수 있고, 옛 존 것이 존 이동 뒤 새 존 입장 HP 보다 늦게 닿을 수 있다:
    /// 받는 쪽은 내 unitId 인데 zoneId 가 마지막 입장 통지의 존과 다르면 버린다.
    /// </summary>
    /// <param name="ZoneId">보낸 존. 받는 쪽은 내 HP 통지가 마지막 입장 통지의 존과 다르면 버린다</param>
    public readonly partial record struct Z2CHpNotify(long UnitId, int Hp, int MaxHp, uint ZoneId) : IPacketData<Z2CHpNotify>
    {
        public const PacketId Id = PacketId.Z2CHpNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 20;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(UnitId);
            writer.WriteInt32(Hp);
            writer.WriteInt32(MaxHp);
            writer.WriteUInt32(ZoneId);
        }

        public static Z2CHpNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadInt32();
            var v2 = reader.ReadInt32();
            var v3 = reader.ReadUInt32();
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CHpNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 내 MP. **본인에게만** 보낸다(둘레는 남의 MP 를 그리지 않는다): 입장 직후, 기술을 쓴 뒤, 자연 회복·물약·레벨 업 뒤.
    /// maxMp 0 = 이 직업은 MP 를 쓰지 않는다(classes.csv max_mp).
    /// 기술·물약(요청 처리 스레드 큐)과 자연 회복(틱)이 따로 보내 늦게 닿을 수 있어 seq 로 옛 값을 가린다.
    /// seq 는 존의 Player 마다 0 부터 센다(되돌아온 입장은 같은 Player 라 이어서 센다). 받는 쪽은 입장 통지에서 다시 세고,
    /// zoneId 가 마지막 입장 통지의 존과 다르면 옛 존 통지라 버린다(옛 존 큰 순번이 새 존 통지를 막지 않게).
    /// </summary>
    /// <param name="Seq">존 서버가 이 사람의 MP·최대 MP 를 바꿀 때마다 1 올린다. 받는 쪽은 입장 통지 뒤 같은 존에서 받은 가장 큰 값보다 작은 것을 버린다(넘침은 차이로 비교)</param>
    /// <param name="ZoneId">보낸 존. 받는 쪽은 마지막 입장 통지의 존과 다르면 버린다</param>
    public readonly partial record struct Z2CMpNotify(int Mp, int MaxMp, uint Seq, uint ZoneId) : IPacketData<Z2CMpNotify>
    {
        public const PacketId Id = PacketId.Z2CMpNotify;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 16;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt32(Mp);
            writer.WriteInt32(MaxMp);
            writer.WriteUInt32(Seq);
            writer.WriteUInt32(ZoneId);
        }

        public static Z2CMpNotify Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt32();
            var v1 = reader.ReadInt32();
            var v2 = reader.ReadUInt32();
            var v3 = reader.ReadUInt32();
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CMpNotify value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 상점 NPC 에게서 산다(Docs/npc-shop.html). 서버가 NPC(같은 존·거리)·품목·개수·골드·가방 자리를 보고, 골드 차감과 아이템 추가를
    /// 한 작업 단위로 한다. 바뀐 골드·가방은 Z2CTaskResult, 결말은 Z2CNpcShopBuyResult.
    /// </summary>
    /// <param name="NpcId">npcs.csv id</param>
    /// <param name="TemplateId">items.csv id</param>
    /// <param name="Count">1 ~ Common::kMaxShopBuyCount</param>
    public readonly partial record struct C2ZNpcShopBuy(ushort NpcId, ushort TemplateId, int Count) : IPacketData<C2ZNpcShopBuy>
    {
        public const PacketId Id = PacketId.C2ZNpcShopBuy;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteUInt16(NpcId);
            writer.WriteUInt16(TemplateId);
            writer.WriteInt32(Count);
        }

        public static C2ZNpcShopBuy Read(ref PacketReader reader)
        {
            var v0 = reader.ReadUInt16();
            var v1 = reader.ReadUInt16();
            var v2 = reader.ReadInt32();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZNpcShopBuy value) => Packets.TryRead(body, out value);
    }

    /// <summary>가방의 묶음 하나에서 count 개를 판다(가진 수까지, 다 팔면 묶음이 지워진다 -- ItemDel). 값은 items.csv sell_price x count.</summary>
    public readonly partial record struct C2ZNpcShopSell(long ItemId, int Count) : IPacketData<C2ZNpcShopSell>
    {
        public const PacketId Id = PacketId.C2ZNpcShopSell;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 12;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(ItemId);
            writer.WriteInt32(Count);
        }

        public static C2ZNpcShopSell Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadInt32();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZNpcShopSell value) => Packets.TryRead(body, out value);
    }

    /// <summary>가방의 물약 하나를 먹는다(묶음에서 1개, 마지막이면 묶음 삭제). 찬 HP·MP 는 Z2CHpNotify·Z2CMpNotify</summary>
    public readonly partial record struct C2ZItemUse(long ItemId) : IPacketData<C2ZItemUse>
    {
        public const PacketId Id = PacketId.C2ZItemUse;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 8;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(ItemId);
        }

        public static C2ZItemUse Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            return new(v0);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out C2ZItemUse value) => Packets.TryRead(body, out value);
    }

    /// <summary>C2ZNpcShopBuy 의 결말(성공 0 또는 EErrorCode). 산 사람에게만. 같은 요청의 Z2CTaskResult 뒤에 온다</summary>
    public readonly partial record struct Z2CNpcShopBuyResult(int ErrorCode, ushort NpcId, ushort TemplateId, int Count) : IPacketData<Z2CNpcShopBuyResult>
    {
        public const PacketId Id = PacketId.Z2CNpcShopBuyResult;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 12;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt32(ErrorCode);
            writer.WriteUInt16(NpcId);
            writer.WriteUInt16(TemplateId);
            writer.WriteInt32(Count);
        }

        public static Z2CNpcShopBuyResult Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt32();
            var v1 = reader.ReadUInt16();
            var v2 = reader.ReadUInt16();
            var v3 = reader.ReadInt32();
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CNpcShopBuyResult value) => Packets.TryRead(body, out value);
    }

    /// <summary>C2ZNpcShopSell 의 결말. gold = 받은 골드(실패면 0)</summary>
    public readonly partial record struct Z2CNpcShopSellResult(int ErrorCode, long ItemId, int Count, long Gold) : IPacketData<Z2CNpcShopSellResult>
    {
        public const PacketId Id = PacketId.Z2CNpcShopSellResult;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 24;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt32(ErrorCode);
            writer.WriteInt64(ItemId);
            writer.WriteInt32(Count);
            writer.WriteInt64(Gold);
        }

        public static Z2CNpcShopSellResult Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt32();
            var v1 = reader.ReadInt64();
            var v2 = reader.ReadInt32();
            var v3 = reader.ReadInt64();
            return new(v0, v1, v2, v3);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CNpcShopSellResult value) => Packets.TryRead(body, out value);
    }

    /// <summary>C2ZItemUse 의 결말. templateId = 먹은 아이템(실패면 0)</summary>
    public readonly partial record struct Z2CItemUseResult(int ErrorCode, long ItemId, ushort TemplateId) : IPacketData<Z2CItemUseResult>
    {
        public const PacketId Id = PacketId.Z2CItemUseResult;
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 14;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt32(ErrorCode);
            writer.WriteInt64(ItemId);
            writer.WriteUInt16(TemplateId);
        }

        public static Z2CItemUseResult Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt32();
            var v1 = reader.ReadInt64();
            var v2 = reader.ReadUInt16();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out Z2CItemUseResult value) => Packets.TryRead(body, out value);
    }
}
