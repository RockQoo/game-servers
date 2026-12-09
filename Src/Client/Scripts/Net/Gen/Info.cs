// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/info.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
namespace GameClient.Net;

public static partial class Packets
{
    /// <summary>
    /// 우편 한 통. **World와 Zone이 같은 타입을 쓴다.**
    ///
    /// 예전에는 World가 `World::MailInfo`, Zone이 `Mail::Info`로 따로 선언하고 "필드는 같지만
    /// 하는 일이 달라 일부러 나눴다"는 주석을 달아뒀었다. 그런데 이 값은 DB에서 읽어 World가
    /// 캐시하고, W2ZEnterZone에 실려 Zone으로 가고, UnitOfWork 스트림으로 다시 World에 돌아온다
    /// -- **세 경로가 같은 필드를 같은 순서로 읽고 쓴다.** 선언이 둘이면 한쪽에 필드를 추가했을
    /// 때 다른 쪽이 조용히 어긋나고, 그게 와이어에서 드러난다.
    ///
    /// 나눠야 할 것은 **데이터가 아니라 행위**다. Zone의 Mail::Model(추가/삭제/만료/롤백)과
    /// World의 캐시는 여전히 별개 클래스이고, 공유하는 것은 이 구조체 하나뿐이다.
    /// 기본 생성 = "값 없음"(IsValid false). 같은 값이 kEmpty 이고, 태스크의 없던 쪽(우편 추가의 Prev, 삭제의 New)에 넣는다(task.yml).
    /// </summary>
    /// <param name="MailId">**전역 유일한 RUID다.** 예전에는 우편함마다 1부터 세는 지역 카운터였는데, 그러면 플레이어끼리 같은 값이 나오고 프로세스를 넘는 핸드오프에서 1부터 다시 시작한다 -- DB의 mail_id가 단독 PK(Src/Server/Sql/mails.sql)라 그대로는 쓸 수 없었다.</param>
    /// <param name="SendUt">보낸 시각(유닉스 초)</param>
    /// <param name="EndUt">만료 시각(유닉스 초)</param>
    public readonly partial record struct MailInfo(long MailId, string Title, string Body, long SendUt, long EndUt) : IPacketData<MailInfo>
    {
        /// <summary>
        /// 제목 상한(UTF-8 바이트). **Src/Server/Sql/mails.sql 의 NVARCHAR(128)과 짝이다.** NVARCHAR 는 바이트가 아니라 글자 수라
        /// ASCII 만 들어와도 넘지 않게 컬럼 크기를 그대로 바이트 상한으로 쓴다(한글이면 42자). 넘겨서 DB 가 "String or binary data
        /// would be truncated"로 실패하는 것보다 낫다. Zone 이 우편을 넣기 전에 본다(PlayerMail, MailTextTooLong).
        /// </summary>
        public const int MaxTitleBytes = 128;
        /// <summary>본문 상한(UTF-8 바이트). mails.sql 의 NVARCHAR(1024)와 짝이다(한글이면 341자, 제목과 같은 이유).</summary>
        public const int MaxBodyBytes = 1024;
        /// <summary>빈 값(서버 kEmpty 와 같은 기본 초기화). 태스크 본문의 없던 쪽(추가의 Prev, 삭제의 New)이 이 값이다.</summary>
        public static readonly MailInfo Empty = new(default, "", "", default, default);

        public int GetWireSize() => 24 + PacketWriter.SizeOf(Title) + PacketWriter.SizeOf(Body);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(MailId);
            writer.WriteString(Title);
            writer.WriteString(Body);
            writer.WriteInt64(SendUt);
            writer.WriteInt64(EndUt);
        }

        public static MailInfo Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadString();
            var v2 = reader.ReadString();
            var v3 = reader.ReadInt64();
            var v4 = reader.ReadInt64();
            return new(v0, v1, v2, v3, v4);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out MailInfo value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 재화 하나의 잔액. **World와 Zone이 같은 타입을 쓴다**(MailInfo와 같은 근거).
    ///
    /// 이 빌드가 모르는 종류가 와이어로 올 수 있지만, `enum class ... : uint8_t`는 밑바탕
    /// 타입이 고정이라 열거자에 없는 값을 담아도 정의된 동작이다. 그래서 정수로 받을 이유가
    /// 없고, 모르는 종류를 걸러내는 건 의미를 아는 곳(Currency::Model 생성자)에서 한다 --
    /// 모르는 종류 하나 때문에 입장을 막지 않는다.
    /// 종류(1바이트) + 잔액(8바이트). 메모리에는 사이에 빈틈이 있어 필드마다 쓴다.
    /// </summary>
    public readonly partial record struct CurrencyInfo(CurrencyType Type, long Amount) : IPacketData<CurrencyInfo>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 9;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteByte((byte)Type);
            writer.WriteInt64(Amount);
        }

        public static CurrencyInfo Read(ref PacketReader reader)
        {
            var v0 = (CurrencyType)reader.ReadByte();
            var v1 = reader.ReadInt64();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out CurrencyInfo value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 가방의 아이템 묶음(스택) 하나. **World와 Zone이 같은 타입을 쓴다**(MailInfo와 같은 근거) --
    /// DB에서 읽어 World가 캐시하고, W2ZEnterZone에 실려 Zone으로 가고, UnitOfWork 스트림으로 돌아온다.
    ///
    /// itemId 는 묶음이 **처음 생길 때만** 발급하는 RUID 다. 같은 종류를 더 주우면 count 만 는다.
    /// 기본 생성 = "값 없음". 같은 값이 kEmpty 이고, 새 묶음 태스크의 Prev 자리("그 묶음이 없었다")에 쓴다(task.yml).
    /// </summary>
    /// <param name="TemplateId">아이템 번호(Shared/Data/items.csv 의 id). 예전 이름은 itemType(EItemType)이었다: EItemType 이 아이템 분류로 바뀌어 이 칸은 더 이상 종류 enum 이 아니라 표의 번호다. 와이어(uint16)와 DB items.item_type 값(깃털 1·털가죽 2·발톱 3)은 그대로다</param>
    public readonly partial record struct ItemStack(long ItemId, ushort TemplateId, int Count) : IPacketData<ItemStack>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 14;
        /// <summary>빈 값(서버 kEmpty 와 같은 기본 초기화). 태스크 본문의 없던 쪽(추가의 Prev, 삭제의 New)이 이 값이다.</summary>
        public static readonly ItemStack Empty = new(default, default, default);

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteInt64(ItemId);
            writer.WriteUInt16(TemplateId);
            writer.WriteInt32(Count);
        }

        public static ItemStack Read(ref PacketReader reader)
        {
            var v0 = reader.ReadInt64();
            var v1 = reader.ReadUInt16();
            var v2 = reader.ReadInt32();
            return new(v0, v1, v2);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out ItemStack value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// 플레이어 한 명의 레벨과 경험치(Docs/levels.html). **World 와 Zone 이 같은 타입을 쓴다**(CurrencyInfo 와 같은 근거) --
    /// DB(players.level·exp) → World LevelCache → W2ZEnterZone → Zone LevelModel → 태스크(LevelUpdate) → World·클라이언트.
    ///
    /// 수치(다음 레벨까지 필요한 양, HP·피해 백분율)는 코드가 아니라 levels.csv 에 있다. World 는 표를 읽지 않으므로 값을 판정하지 않고
    /// 존이 정한 결과를 거울처럼 들고 있는다(이전 값이 캐시와 같은지만 본다, LevelCache::Verify).
    /// 레벨(1바이트) + 경험치(4바이트) = 5바이트.
    /// </summary>
    /// <param name="Level">1 부터. 상한은 Shared/Data/levels.csv 의 마지막 줄(exp_to_next 0)이 정하고 코드 상한은 uint8_t(255)다</param>
    /// <param name="Exp">**이 레벨 안에서** 모은 양(레벨이 오르면 넘친 만큼만 남는다). 최대 레벨이면 0 에 멈춘다</param>
    public readonly partial record struct LevelInfo(byte Level, int Exp) : IPacketData<LevelInfo>
    {
        /// <summary>와이어 고정 크기(생성기 계산).</summary>
        public const int WireSize = 5;

        public int GetWireSize() => WireSize;

        public void Write(ref PacketWriter writer)
        {
            writer.WriteByte(Level);
            writer.WriteInt32(Exp);
        }

        public static LevelInfo Read(ref PacketReader reader)
        {
            var v0 = reader.ReadByte();
            var v1 = reader.ReadInt32();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out LevelInfo value) => Packets.TryRead(body, out value);
    }

    /// <summary>
    /// UnitOfWork 태스크 하나. `kind` 의 뜻은 Common::ETaskType(task.yml)이 정하고, `payload` 의 내용은 그 kind 가
    /// 정한다 -- 패킷은 해석하지 않는다. payload 앞에 길이가 붙어서, 모르는 kind 는 읽는 쪽이 건너뛸 수 있다.
    /// World 로 가는 Z2WUnitOfWorkStream 과 클라이언트로 가는 Z2CTaskResult 가 같은 목록을 싣는다.
    /// </summary>
    public readonly partial record struct TaskRecord(ushort Kind, byte[] Payload) : IPacketData<TaskRecord>
    {

        public int GetWireSize() => 2 + 2 + (Payload?.Length ?? 0);

        public void Write(ref PacketWriter writer)
        {
            writer.WriteUInt16(Kind);
            writer.WriteBytes(Payload);
        }

        public static TaskRecord Read(ref PacketReader reader)
        {
            var v0 = reader.ReadUInt16();
            var v1 = reader.ReadBytes();
            return new(v0, v1);
        }

        public byte[] ToBytes() => Packets.ToBytes(this);

        public static bool TryRead(ReadOnlySpan<byte> body, out TaskRecord value) => Packets.TryRead(body, out value);
    }
}
