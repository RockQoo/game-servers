// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/info.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 크기 계산이 맞음(PacketBytes.Check).
// 같은 샘플·바이트를 C++ 생성 테스트(Src/Server/ZoneServer/Tests/Gen)도 본다.
using GameClient.Net;

namespace ClientTests;

[TestClass]
public sealed class InfoBytesTests
{
    [TestMethod]
    public void MailInfo() =>
        PacketBytes.Check(new Packets.MailInfo(-1000000007001L, "가2", "가3", 4000000028001L, -5000000035001L), "A7D45A2B17FFFFFF0400EAB080320400EAB0803361AD9452A30300004727C6D873FBFFFF");

    [TestMethod]
    public void CurrencyInfo() =>
        PacketBytes.Check(new Packets.CurrencyInfo(CurrencyType.Gold, 2000000014001L), "01B1564AA9D1010000");

    [TestMethod]
    public void ItemStack() =>
        PacketBytes.Check(new Packets.ItemStack(-1000000007001L, ItemType.Claw, -300010), "A7D45A2B17FFFFFF0300166CFBFF");

    [TestMethod]
    public void LevelInfo() =>
        PacketBytes.Check(new Packets.LevelInfo((byte)2, 200007), "02470D0300");

    [TestMethod]
    public void TaskRecord() =>
        PacketBytes.Check(new Packets.TaskRecord((ushort)258, new byte[] { 2, 3, 4 }), "02010300020304");
}
