// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-zone.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 크기 계산이 맞음(PacketBytes.Check).
// 같은 샘플·바이트를 C++ 생성 테스트(Src/Server/ZoneServer/Tests/Gen)도 본다.
using GameClient.Net;

namespace ClientTests;

[TestClass]
public sealed class ClientZoneBytesTests
{
    [TestMethod]
    public void Position() =>
        PacketBytes.Check(new Packets.Position(-1.25f, 2.5f), "0000A0BF00002040");

    [TestMethod]
    public void Direction() =>
        PacketBytes.Check(new Packets.Direction(-1.25f, 2.5f), "0000A0BF00002040");

    [TestMethod]
    public void UnitMove() =>
        PacketBytes.Check(new Packets.UnitMove(-1000000007001L, new Packets.Position(2.5f, -3.75f)), "A7D45A2B17FFFFFF00002040000070C0");

    [TestMethod]
    public void UnitInfo() =>
        PacketBytes.Check(new Packets.UnitInfo(-1000000007001L, UnitKind.Monster, (byte)4, new Packets.Position(4.0f, -5.25f), 600019, -700022, (byte)9, BotKind.Dev, BotState.Dead), "A7D45A2B17FFFFFF0104000080400000A8C0D32709008A51F5FF090201");

    [TestMethod]
    public void C2ZEcho() =>
        PacketBytes.Check(new Packets.C2ZEcho(new byte[] { 1, 2, 3 }), "0300010203");

    [TestMethod]
    public void C2ZChat() =>
        PacketBytes.Check(new Packets.C2ZChat("가1"), "0400EAB08031");

    [TestMethod]
    public void C2ZMove() =>
        PacketBytes.Check(new Packets.C2ZMove(new Packets.Position(-1.25f, 2.5f)), "0000A0BF00002040");

    [TestMethod]
    public void C2ZDodge() =>
        PacketBytes.Check(new Packets.C2ZDodge(new Packets.Position(-1.25f, 2.5f)), "0000A0BF00002040");

    [TestMethod]
    public void C2ZMailAdd() =>
        PacketBytes.Check(new Packets.C2ZMailAdd("가1", "가2", -3000000021001L), "0400EAB080310400EAB08032F77D108245FDFFFF");

    [TestMethod]
    public void C2ZMailDel() =>
        PacketBytes.Check(new Packets.C2ZMailDel(-1000000007001L), "A7D45A2B17FFFFFF");

    [TestMethod]
    public void C2ZMailBuy() =>
        PacketBytes.Check(new Packets.C2ZMailBuy("가1", "가2", -3000000021001L, 4000000028001L), "0400EAB080310400EAB08032F77D108245FDFFFF61AD9452A3030000");

    [TestMethod]
    public void C2ZAttack() =>
        PacketBytes.Check(new Packets.C2ZAttack(-1000000007001L, (byte)3, new Packets.Direction(-3.75f, 4.0f)), "A7D45A2B17FFFFFF03000070C000008040");

    [TestMethod]
    public void C2ZBotState() =>
        PacketBytes.Check(new Packets.C2ZBotState(BotState.Resting), "02");

    [TestMethod]
    public void C2ZPickup() =>
        PacketBytes.Check(new Packets.C2ZPickup(-1000000007001L), "A7D45A2B17FFFFFF");

    [TestMethod]
    public void Z2CEcho() =>
        PacketBytes.Check(new Packets.Z2CEcho(new byte[] { 1, 2, 3 }), "0300010203");

    [TestMethod]
    public void Z2CBotStateNotify() =>
        PacketBytes.Check(new Packets.Z2CBotStateNotify(-1000000007001L, BotKind.Offline, BotState.Hunting), "A7D45A2B17FFFFFF0104");

    [TestMethod]
    public void Z2CEnterZoneNotify() =>
        PacketBytes.Check(new Packets.Z2CEnterZoneNotify(-1000000007001L, 200007u), "A7D45A2B17FFFFFF470D0300");

    [TestMethod]
    public void Z2CMoveNotify() =>
        PacketBytes.Check(new Packets.Z2CMoveNotify(new Packets.UnitMove[] { new Packets.UnitMove(-1000000007001L, new Packets.Position(2.5f, -3.75f)), new Packets.UnitMove(4000000028001L, new Packets.Position(-5.25f, 6.5f)) }), "0200A7D45A2B17FFFFFF00002040000070C061AD9452A30300000000A8C00000D040");

    [TestMethod]
    public void Z2CAttackNotify() =>
        PacketBytes.Check(new Packets.Z2CAttackNotify(-1000000007001L, 2000000014001L, (byte)4, 400013, -500016, new Packets.Position(6.5f, -7.75f), new Packets.Position(8.0f, -9.25f), 1000031u, new Packets.Position(-11.75f, 12.0f)), "A7D45A2B17FFFFFFB1564AA9D1010000048D1A0600D05EF8FF0000D0400000F8C000000041000014C15F420F0000003CC100004041");

    [TestMethod]
    public void Z2CAttackRejected() =>
        PacketBytes.Check(new Packets.Z2CAttackRejected(-1000000007001L, (byte)3, AttackReject.TargetDead), "A7D45A2B17FFFFFF0304");

    [TestMethod]
    public void Z2CSkillNotify() =>
        PacketBytes.Check(new Packets.Z2CSkillNotify(-1000000007001L, 2000000014001L, (byte)4, SkillPhase.CastCancel, -500016, new Packets.Position(6.5f, -7.75f), new Packets.Position(8.0f, -9.25f)), "A7D45A2B17FFFFFFB1564AA9D10100000401D05EF8FF0000D0400000F8C000000041000014C1");

    [TestMethod]
    public void Z2CRespawnNotify() =>
        PacketBytes.Check(new Packets.Z2CRespawnNotify(-1000000007001L, new Packets.Position(2.5f, -3.75f), 400013), "A7D45A2B17FFFFFF00002040000070C08D1A0600");

    [TestMethod]
    public void Z2CLevelUpNotify() =>
        PacketBytes.Check(new Packets.Z2CLevelUpNotify(-1000000007001L, (byte)3, -300010, 400013), "A7D45A2B17FFFFFF03166CFBFF8D1A0600");

    [TestMethod]
    public void Z2CMoveCorrect() =>
        PacketBytes.Check(new Packets.Z2CMoveCorrect(new Packets.Position(-1.25f, 2.5f), MoveReject.TooFast), "0000A0BF0000204004");

    [TestMethod]
    public void Z2CPlayerSnapshot() =>
        PacketBytes.Check(new Packets.Z2CPlayerSnapshot(new Packets.LevelInfo((byte)2, 200007), new Packets.CurrencyInfo[] { new Packets.CurrencyInfo(CurrencyType.Gold, 4000000028001L), new Packets.CurrencyInfo(CurrencyType.Gold, 6000000042001L) }, new Packets.ItemStack[] { new Packets.ItemStack(-7000000049001L, (ushort)2057, -900028), new Packets.ItemStack(10000000070001L, (ushort)2828, 1200037) }, (ushort)3342, new Packets.MailInfo[] { new Packets.MailInfo(14000000098001L, "가15", "가16", -17000000119001L, 18000000126001L), new Packets.MailInfo(-19000000133001L, "가20", "가21", 22000000154001L, -23000000161001L) }), "02470D030002000161AD9452A3030000011104DFFB74050000020097D07B2FA2F9FFFF09084444F2FF71B1734E180900000C0BA54F12000E0D0200D15E08A1BB0C00000500EAB08031350500EAB0803136271F08E189F0FFFF310C9DF35E10000077C8BD37B8EEFFFF0500EAB08032300500EAB080323191B9314602140000171B29E514EBFFFF");

    [TestMethod]
    public void Z2CUnitAppear() =>
        PacketBytes.Check(new Packets.Z2CUnitAppear(new Packets.UnitInfo[] { new Packets.UnitInfo(-1000000007001L, UnitKind.Monster, (byte)4, new Packets.Position(4.0f, -5.25f), 600019, -700022, (byte)9, BotKind.Dev, BotState.Dead), new Packets.UnitInfo(-11000000077001L, UnitKind.Monster, (byte)14, new Packets.Position(14.5f, -15.75f), 1600049, -1700052, (byte)19, BotKind.Dev, BotState.Dead) }), "0200A7D45A2B17FFFFFF0104000080400000A8C0D32709008A51F5FF0902013723E7DCFEF5FFFF010E0000684100007CC1316A18002C0FE6FF130201");

    [TestMethod]
    public void Z2CUnitDisappear() =>
        PacketBytes.Check(new Packets.Z2CUnitDisappear(new long[] { -1000000007001L, 2000000014001L }), "0200A7D45A2B17FFFFFFB1564AA9D1010000");

    [TestMethod]
    public void Z2CChatNotify() =>
        PacketBytes.Check(new Packets.Z2CChatNotify(-1000000007001L, "가2"), "A7D45A2B17FFFFFF0400EAB08032");

    [TestMethod]
    public void Z2CTaskResult() =>
        PacketBytes.Check(new Packets.Z2CTaskResult(-100004, (ushort)515, -3000000021001L, new Packets.TaskRecord[] { new Packets.TaskRecord((ushort)1029, new byte[] { 5, 6, 7 }), new Packets.TaskRecord((ushort)1543, new byte[] { 7, 8, 9 }) }), "5C79FEFF0302F77D108245FDFFFF02000504030005060707060300070809");

    [TestMethod]
    public void Z2CHpNotify() =>
        PacketBytes.Check(new Packets.Z2CHpNotify(-1000000007001L, 200007, -300010, 400013u), "A7D45A2B17FFFFFF470D0300166CFBFF8D1A0600");

    [TestMethod]
    public void Z2CMpNotify() =>
        PacketBytes.Check(new Packets.Z2CMpNotify(-100004, 200007, 300010u, 400013u), "5C79FEFF470D0300EA9304008D1A0600");

    [TestMethod]
    public void C2ZNpcShopBuy() =>
        PacketBytes.Check(new Packets.C2ZNpcShopBuy((ushort)258, (ushort)515, -300010), "02010302166CFBFF");

    [TestMethod]
    public void C2ZNpcShopSell() =>
        PacketBytes.Check(new Packets.C2ZNpcShopSell(-1000000007001L, 200007), "A7D45A2B17FFFFFF470D0300");

    [TestMethod]
    public void C2ZItemUse() =>
        PacketBytes.Check(new Packets.C2ZItemUse(-1000000007001L), "A7D45A2B17FFFFFF");

    [TestMethod]
    public void Z2CNpcShopBuyResult() =>
        PacketBytes.Check(new Packets.Z2CNpcShopBuyResult(-100004, (ushort)515, (ushort)772, 400013), "5C79FEFF030204038D1A0600");

    [TestMethod]
    public void Z2CNpcShopSellResult() =>
        PacketBytes.Check(new Packets.Z2CNpcShopSellResult(-100004, 2000000014001L, -300010, 4000000028001L), "5C79FEFFB1564AA9D1010000166CFBFF61AD9452A3030000");

    [TestMethod]
    public void Z2CItemUseResult() =>
        PacketBytes.Check(new Packets.Z2CItemUseResult(-100004, 2000000014001L, (ushort)772), "5C79FEFFB1564AA9D10100000403");
}
