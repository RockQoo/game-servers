// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 크기 계산이 맞음(PacketBytes.Check).
// 같은 샘플·바이트를 C++ 생성 테스트(Src/Server/ZoneServer/Tests/Gen)도 본다.
using GameClient.Net;

namespace ClientTests;

[TestClass]
public sealed class ClientWorldBytesTests
{
    [TestMethod]
    public void C2WLogin() =>
        PacketBytes.Check(new Packets.C2WLogin("가1", "가2", CharacterClass.Mage), "0400EAB080310400EAB0803202");

    [TestMethod]
    public void W2CLogin() =>
        PacketBytes.Check(new Packets.W2CLogin(ErrorCode.RequestAborted, 2000000014001L, "가3", CharacterClass.Knight, new Packets.LevelInfo((byte)6, 600019)), "02000000B1564AA9D10100000400EAB080330106D3270900");

    [TestMethod]
    public void C2WPing() =>
        PacketBytes.Check(new Packets.C2WPing(), "");
}
