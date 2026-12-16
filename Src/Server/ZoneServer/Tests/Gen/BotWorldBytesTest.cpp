// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/bot-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).
// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.
#include "Server/ZoneServer/Tests/WireBytesCheck.h"

#include "Server/Common/Gen/BotWorld.h"

namespace
{
    using namespace Common;

    TEST(BotWorldBytesTest, W2BOfflineStart)
    {
        const auto sample = W2BOfflineStart{.playerId = -1000000007001, .playerName = "가2", .characterClass = ECharacterClass::Knight, .token = BotToken{.high = 40000000077ULL, .low = 50000000096ULL}, .attackSkill = SkillId{7}, .waypoints = {Position{.x = -7.75f, .y = 8.0f}, Position{.x = -9.25f, .y = 10.5f}}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0400EAB08032014D902F500900000060743BA40B0000000702000000F8C000000041000014C100002841");
    }

    TEST(BotWorldBytesTest, B2WDevBotRegister)
    {
        const auto sample = B2WDevBotRegister{.playerName = "가1", .token = BotToken{.high = 20000000039ULL, .low = 30000000058ULL}};
        Tests::CheckWireBytes(sample, "0400EAB0803127C817A8040000003AAC23FC06000000");
    }

    TEST(BotWorldBytesTest, B2WDevBotRegisterDone)
    {
        const auto sample = B2WDevBotRegisterDone{.count = 100004};
        Tests::CheckWireBytes(sample, "A4860100");
    }

    TEST(BotWorldBytesTest, W2BDevBotRegistered)
    {
        const auto sample = W2BDevBotRegistered{.count = 100004};
        Tests::CheckWireBytes(sample, "A4860100");
    }
}
