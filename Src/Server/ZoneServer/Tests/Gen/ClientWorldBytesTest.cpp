// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).
// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.
#include "Server/ZoneServer/Tests/WireBytesCheck.h"

#include "Server/Common/Gen/ClientWorld.h"

namespace
{
    using namespace Common;

    TEST(ClientWorldBytesTest, C2WLogin)
    {
        const auto sample = C2WLogin{.playerName = "가1", .password = "가2", .characterClass = ECharacterClass::Mage};
        Tests::CheckWireBytes(sample, "0400EAB080310400EAB0803202");
    }

    TEST(ClientWorldBytesTest, W2CLogin)
    {
        const auto sample = W2CLogin{.errorCode = EErrorCode::RequestAborted, .playerId = 2000000014001, .playerName = "가3", .characterClass = ECharacterClass::Knight, .level = LevelInfo{.level = 6, .exp = 600019}};
        Tests::CheckWireBytes(sample, "02000000B1564AA9D10100000400EAB080330106D3270900");
    }

    TEST(ClientWorldBytesTest, C2WPing)
    {
        const auto sample = C2WPing{};
        Tests::CheckWireBytes(sample, "");
    }
}
