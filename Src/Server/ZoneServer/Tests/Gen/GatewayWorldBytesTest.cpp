// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/gateway-world.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).
// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.
#include "Server/ZoneServer/Tests/WireBytesCheck.h"

#include "Server/Common/Gen/GatewayWorld.h"

namespace
{
    using namespace Common;

    TEST(GatewayWorldBytesTest, G2WClientConnected)
    {
        const auto sample = G2WClientConnected{};
        Tests::CheckWireBytes(sample, "");
    }

    TEST(GatewayWorldBytesTest, G2WClientDisconnected)
    {
        const auto sample = G2WClientDisconnected{};
        Tests::CheckWireBytes(sample, "");
    }

    TEST(GatewayWorldBytesTest, W2GDisconnectClient)
    {
        const auto sample = W2GDisconnectClient{.clientSessionId = 10000000020ULL};
        Tests::CheckWireBytes(sample, "14E40B5402000000");
    }
}
