using GameClient.Net;

namespace ClientTests;

// 바이트 형식은 서버 Common 패킷의 SERIALIZE_FIELDS 순서와 같아야 한다.
[TestClass]
public sealed class ProtocolTests
{
    // 기술 번호도 이 함수가 읽는다(바깥에서 오프셋으로 읽지 않는다).
    [TestMethod]
    public void AttackRejectedReadsTargetSkillAndReason()
    {
        byte[] body = [0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 6, 3];
        Assert.IsTrue(Packets.TryReadAttackRejected(body, out var target, out var skill, out var reason));
        Assert.AreEqual(0x0102030405060708L, target);
        Assert.AreEqual((byte)6, skill);
        Assert.AreEqual((byte)3, reason);
    }

    [TestMethod]
    public void AttackRejectedShortBodyFails()
    {
        Assert.IsFalse(Packets.TryReadAttackRejected(new byte[9], out _, out var skill, out _));
        Assert.AreEqual((byte)0, skill);
    }
}

// 바이트는 서버 PacketFormatTest.TaskBodyIsNewThenPrevOfTheSameType·ReadTaskReadsTheSameTypeAndRejectsMismatch 와 같다.
[TestClass]
public sealed class TaskReadTests
{
    [TestMethod]
    public void CurrencyUpdateIsNewThenPrev()
    {
        var payload = Convert.FromHexString("01" + "9600000000000000" + "01" + "6400000000000000");
        Assert.IsTrue(TaskKinds.TryReadCurrencyUpdate(new Packets.TaskRecord(TaskKinds.CurrencyUpdate, payload), out var next, out var prev));
        Assert.AreEqual(new Packets.CurrencyInfo(CurrencyType.Gold, 150), next);
        Assert.AreEqual(new Packets.CurrencyInfo(CurrencyType.Gold, 100), prev);
    }

    // 종류가 다르거나, 모자라거나, 남으면 false.
    [TestMethod]
    public void ItemCountReadsBothStacksAndRejectsMismatch()
    {
        var payload = Convert.FromHexString("1500000000000000" + "0300" + "03000000" + "1500000000000000" + "0300" + "01000000");
        var record = new Packets.TaskRecord(TaskKinds.ItemCount, payload);
        Assert.IsTrue(TaskKinds.TryReadItemCount(record, out var next, out var prev));
        Assert.AreEqual(new Packets.ItemStack(21, ItemType.Claw, 3), next);
        Assert.AreEqual(new Packets.ItemStack(21, ItemType.Claw, 1), prev);

        Assert.IsFalse(TaskKinds.TryReadItemAdd(record, out _, out _), "같은 값 타입이어도 종류가 다르면 실패");
        Assert.IsFalse(TaskKinds.TryReadItemCount(new Packets.TaskRecord(TaskKinds.ItemCount, payload[..^1]), out _, out _), "모자람");
        Assert.IsFalse(TaskKinds.TryReadItemCount(new Packets.TaskRecord(TaskKinds.ItemCount, [.. payload, 0]), out var left, out _), "남는 바이트");
        Assert.AreEqual(default, left);
    }

    // Packets.MailInfo.Empty = 서버 kEmpty.
    [TestMethod]
    public void MailAddPrevAndMailDelNextAreEmpty()
    {
        var mail = new Packets.MailInfo(11, "t", "b", 1000, 2000);
        var added = new Packets.TaskRecord(TaskKinds.MailAdd, [.. Packets.ToBytes(mail), .. Packets.ToBytes(Packets.MailInfo.Empty)]);
        Assert.AreEqual(28, Packets.MailInfo.Empty.GetWireSize(), "빈 우편 = 28바이트(서버 kEmpty 와 같다)");
        Assert.IsTrue(TaskKinds.TryReadMailAdd(added, out var next, out var prev));
        Assert.AreEqual(mail, next);
        Assert.AreEqual(Packets.MailInfo.Empty, prev);

        var removed = new Packets.TaskRecord(TaskKinds.MailDel, [.. Packets.ToBytes(Packets.MailInfo.Empty), .. Packets.ToBytes(mail)]);
        Assert.IsTrue(TaskKinds.TryReadMailDel(removed, out var gone, out var original));
        Assert.AreEqual(Packets.MailInfo.Empty, gone);
        Assert.AreEqual(mail.MailId, original.MailId);
    }

    // 서버 Common::ReadTask 와 같은 순서(종류부터).
    [TestMethod]
    public void TryReadPairedChecksKindBeforeReading()
    {
        var record = new Packets.TaskRecord(TaskKinds.MailAdd, [1, 0, 0, 0, 2, 0, 0, 0]);
        CountingValue.Reads = 0;
        Assert.IsFalse(TaskKinds.TryReadPaired<CountingValue>(record, TaskKinds.MailDel, out var next, out var prev));
        Assert.AreEqual(0, CountingValue.Reads, "종류가 다르면 값을 읽지 않는다");
        Assert.AreEqual(default, next);
        Assert.AreEqual(default, prev);

        Assert.IsTrue(TaskKinds.TryReadPaired(record, TaskKinds.MailAdd, out next, out prev));
        Assert.AreEqual(2, CountingValue.Reads);
        Assert.AreEqual(new CountingValue(1), next);
        Assert.AreEqual(new CountingValue(2), prev);
    }

    private readonly record struct CountingValue(int Value) : IPacketData<CountingValue>
    {
        public static int Reads;

        public int GetWireSize() => 4;

        public void Write(ref PacketWriter writer) => writer.WriteInt32(Value);

        public static CountingValue Read(ref PacketReader reader)
        {
            Reads++;
            return new CountingValue(reader.ReadInt32());
        }
    }
}
