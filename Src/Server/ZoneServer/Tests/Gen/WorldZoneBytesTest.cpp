// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/world-zone.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).
// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.
#include "Server/ZoneServer/Tests/WireBytesCheck.h"

#include "Server/Common/Gen/WorldZone.h"

namespace
{
    using namespace Common;

    TEST(WorldZoneBytesTest, W2ZEnterZoneHead)
    {
        const auto sample = W2ZEnterZoneHead{.zoneId = ZoneId{100004}, .x = 2.5f, .y = -3.75f};
        Tests::CheckWireBytes(sample, "A486010000002040000070C0");
    }

    TEST(WorldZoneBytesTest, GhostState)
    {
        const auto sample = GhostState{.unit = UnitAppearInfo{.unitId = UnitId{-1000000007001}, .kind = EUnitKind::Monster, .variant = 4, .position = Position{.x = 4.0f, .y = -5.25f}, .hp = 600019, .maxHp = -700022, .level = 9}, .handingOff = true};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0104000080400000A8C0D32709008A51F5FF0901");
    }

    TEST(WorldZoneBytesTest, GhostEvent)
    {
        const auto sample = GhostEvent{.subject = UnitId{-1000000007001}, .position = Position{.x = 2.5f, .y = -3.75f}, .visibleRange = true, .innerPacketId = 1286, .payload = {std::byte{0x06}, std::byte{0x07}, std::byte{0x08}}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF00002040000070C00106050300060708");
    }

    TEST(WorldZoneBytesTest, GhostHit)
    {
        const auto sample = GhostHit{.attacker = UnitId{-1000000007001}, .target = UnitId{2000000014001}, .targetZone = ZoneId{300010}, .skill = SkillId{5}, .damage = -500016, .attackerAt = Position{.x = 6.5f, .y = -7.75f}, .targetAt = Position{.x = 8.0f, .y = -9.25f}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFFB1564AA9D1010000EA93040005D05EF8FF0000D0400000F8C000000041000014C1");
    }

    TEST(WorldZoneBytesTest, Z2WZoneRegister)
    {
        const auto sample = Z2WZoneRegister{.zoneId = ZoneId{100004}, .channel = ChannelId{515}, .xMin = -3.75f, .xMax = 4.0f, .yMin = -5.25f, .yMax = 6.5f};
        Tests::CheckWireBytes(sample, "A48601000302000070C0000080400000A8C00000D040");
    }

    TEST(WorldZoneBytesTest, W2ZEnterZone)
    {
        const auto sample = W2ZEnterZone{.head = W2ZEnterZoneHead{.zoneId = ZoneId{100004}, .x = 2.5f, .y = -3.75f}, .gatewayLinkId = 40000000077ULL, .characterClass = ECharacterClass::Mage, .level = LevelInfo{.level = 7, .exp = -700022}, .mails = {MailInfo{.mailId = MailId{8000000056001}, .title = "가9", .body = "가10", .sendUt = -11000000077001, .endUt = 12000000084001}, MailInfo{.mailId = MailId{-13000000091001}, .title = "가14", .body = "가15", .sendUt = 16000000112001, .endUt = -17000000119001}}, .currencies = {CurrencyInfo{.type = ECurrencyType::Gold, .amount = -19000000133001}, CurrencyInfo{.type = ECurrencyType::Gold, .amount = -21000000147001}}, .items = {ItemInfo{.itemId = ItemId{22000000154001}, .itemType = EItemType::Claw, .count = 2400073}, ItemInfo{.itemId = ItemId{-25000000175001}, .itemType = EItemType::Claw, .count = -2700082}}, .moveRejects = 2800085};
        Tests::CheckWireBytes(sample, "A486010000002040000070C04D902F500900000002078A51F5FF0200C15A29A5460700000400EAB080390500EAB08031303723E7DCFEF5FFFF2108BEF7E90A000087CC9C332DF4FFFF0500EAB08031340500EAB080313581B5524A8D0E0000271F08E189F0FFFF02000177C8BD37B8EEFFFF01C771738EE6ECFFFF020091B93146021400000300499F240067C4DE3B43E9FFFF0300CECCD6FFD5B92A00");
    }

    TEST(WorldZoneBytesTest, Z2WZoneTransfer)
    {
        const auto sample = Z2WZoneTransfer{.zoneId = ZoneId{100004}, .x = 2.5f, .y = -3.75f, .moveRejects = 400013};
        Tests::CheckWireBytes(sample, "A486010000002040000070C08D1A0600");
    }

    TEST(WorldZoneBytesTest, W2ZLeaveZone)
    {
        const auto sample = W2ZLeaveZone{.reason = ELeaveReason::Handoff};
        Tests::CheckWireBytes(sample, "01");
    }

    TEST(WorldZoneBytesTest, Z2WLeaveZoneDone)
    {
        const auto sample = Z2WLeaveZoneDone{.zoneId = ZoneId{100004}};
        Tests::CheckWireBytes(sample, "A4860100");
    }

    TEST(WorldZoneBytesTest, Z2WGhostSync)
    {
        const auto sample = Z2WGhostSync{.zoneId = ZoneId{100004}, .channel = ChannelId{515}, .tickSeq = 30000000058ULL, .sentAtUs = 4000000028001, .last = true, .units = {GhostState{.unit = UnitAppearInfo{.unitId = UnitId{6000000042001}, .kind = EUnitKind::Loot, .variant = 9, .position = Position{.x = -9.25f, .y = 10.5f}, .hp = -1100034, .maxHp = 1200037, .level = 14}, .handingOff = true}, GhostState{.unit = UnitAppearInfo{.unitId = UnitId{-15000000105001}, .kind = EUnitKind::Monster, .variant = 18, .position = Position{.x = 18.5f, .y = -19.75f}, .hp = 2000061, .maxHp = -2100064, .level = 23}, .handingOff = true}}, .events = {GhostEvent{.subject = UnitId{24000000168001}, .position = Position{.x = -25.25f, .y = 26.5f}, .visibleRange = true, .innerPacketId = 7197, .payload = {std::byte{0x1D}, std::byte{0x1E}, std::byte{0x1F}}}, GhostEvent{.subject = UnitId{30000000210001}, .position = Position{.x = -31.75f, .y = 32.0f}, .visibleRange = true, .innerPacketId = 8739, .payload = {std::byte{0x23}, std::byte{0x24}, std::byte{0x25}}}}, .hits = {GhostHit{.attacker = UnitId{36000000252001}, .target = UnitId{-37000000259001}, .targetZone = ZoneId{3800115}, .skill = SkillId{40}, .damage = 4000121, .attackerAt = Position{.x = -41.25f, .y = 42.5f}, .targetAt = Position{.x = -43.75f, .y = 44.0f}}, GhostHit{.attacker = UnitId{-45000000315001}, .target = UnitId{46000000322001}, .targetZone = ZoneId{4700142}, .skill = SkillId{49}, .damage = -4900148, .attackerAt = Position{.x = 50.5f, .y = -51.75f}, .targetAt = Position{.x = 52.0f, .y = -53.25f}}}};
        Tests::CheckWireBytes(sample, "A486010003023AAC23FC0600000061AD9452A30300000102001104DFFB740500000209000014C100002841FE36EFFFA54F12000E01D775528A5BF2FFFF01120000944100009EC1BD841E00A0F4DFFF1701020041107CEFD31500000000CAC10000D441011D1C03001D1E1F51145BEB481B00000000FEC1000000420123220300232425020061183AE7BD20000047BC204459DEFFFF33FC39002879093D00000025C200002A4200002FC2000030428761F79E12D7FFFFD1C9AD35D6290000EEB7470031CC3AB5FF00004A4200004FC200005042000055C2");
    }

    TEST(WorldZoneBytesTest, W2ZGhostSync)
    {
        const auto sample = W2ZGhostSync{.zoneId = ZoneId{100004}, .channel = ChannelId{515}, .tickSeq = 30000000058ULL, .sentAtUs = 4000000028001, .last = true, .units = {GhostState{.unit = UnitAppearInfo{.unitId = UnitId{6000000042001}, .kind = EUnitKind::Loot, .variant = 9, .position = Position{.x = -9.25f, .y = 10.5f}, .hp = -1100034, .maxHp = 1200037, .level = 14}, .handingOff = true}, GhostState{.unit = UnitAppearInfo{.unitId = UnitId{-15000000105001}, .kind = EUnitKind::Monster, .variant = 18, .position = Position{.x = 18.5f, .y = -19.75f}, .hp = 2000061, .maxHp = -2100064, .level = 23}, .handingOff = true}}, .events = {GhostEvent{.subject = UnitId{24000000168001}, .position = Position{.x = -25.25f, .y = 26.5f}, .visibleRange = true, .innerPacketId = 7197, .payload = {std::byte{0x1D}, std::byte{0x1E}, std::byte{0x1F}}}, GhostEvent{.subject = UnitId{30000000210001}, .position = Position{.x = -31.75f, .y = 32.0f}, .visibleRange = true, .innerPacketId = 8739, .payload = {std::byte{0x23}, std::byte{0x24}, std::byte{0x25}}}}, .hits = {GhostHit{.attacker = UnitId{36000000252001}, .target = UnitId{-37000000259001}, .targetZone = ZoneId{3800115}, .skill = SkillId{40}, .damage = 4000121, .attackerAt = Position{.x = -41.25f, .y = 42.5f}, .targetAt = Position{.x = -43.75f, .y = 44.0f}}, GhostHit{.attacker = UnitId{-45000000315001}, .target = UnitId{46000000322001}, .targetZone = ZoneId{4700142}, .skill = SkillId{49}, .damage = -4900148, .attackerAt = Position{.x = 50.5f, .y = -51.75f}, .targetAt = Position{.x = 52.0f, .y = -53.25f}}}};
        Tests::CheckWireBytes(sample, "A486010003023AAC23FC0600000061AD9452A30300000102001104DFFB740500000209000014C100002841FE36EFFFA54F12000E01D775528A5BF2FFFF01120000944100009EC1BD841E00A0F4DFFF1701020041107CEFD31500000000CAC10000D441011D1C03001D1E1F51145BEB481B00000000FEC1000000420123220300232425020061183AE7BD20000047BC204459DEFFFF33FC39002879093D00000025C200002A4200002FC2000030428761F79E12D7FFFFD1C9AD35D6290000EEB7470031CC3AB5FF00004A4200004FC200005042000055C2");
    }

    TEST(WorldZoneBytesTest, Z2WUnitOfWorkStream)
    {
        const auto sample = Z2WUnitOfWorkStream{.requestId = -1000000007001, .tasks = {TaskRecord{.kind = 515, .payload = {std::byte{0x03}, std::byte{0x04}, std::byte{0x05}}}, TaskRecord{.kind = 1029, .payload = {std::byte{0x05}, std::byte{0x06}, std::byte{0x07}}}}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF02000302030003040505040300050607");
    }
}
