// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/info.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).
// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.
#include "Server/ZoneServer/Tests/WireBytesCheck.h"

#include "Server/Common/Gen/Info.h"

namespace
{
    using namespace Common;

    TEST(InfoBytesTest, MailInfo)
    {
        const auto sample = MailInfo{.mailId = MailId{-1000000007001}, .title = "가2", .body = "가3", .sendUt = 4000000028001, .endUt = -5000000035001};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0400EAB080320400EAB0803361AD9452A30300004727C6D873FBFFFF");
    }

    TEST(InfoBytesTest, CurrencyInfo)
    {
        const auto sample = CurrencyInfo{.type = ECurrencyType::Gold, .amount = 2000000014001};
        Tests::CheckWireBytes(sample, "01B1564AA9D1010000");
    }

    TEST(InfoBytesTest, ItemInfo)
    {
        const auto sample = ItemInfo{.itemId = ItemId{-1000000007001}, .itemType = EItemType::Claw, .count = -300010};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0300166CFBFF");
    }

    TEST(InfoBytesTest, LevelInfo)
    {
        const auto sample = LevelInfo{.level = 2, .exp = 200007};
        Tests::CheckWireBytes(sample, "02470D0300");
    }

    TEST(InfoBytesTest, TaskRecord)
    {
        const auto sample = TaskRecord{.kind = 258, .payload = {std::byte{0x02}, std::byte{0x03}, std::byte{0x04}}};
        Tests::CheckWireBytes(sample, "02010300020304");
    }
}
