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
        const auto sample = GhostState{.unit = UnitAppearInfo{.unitId = UnitId{-1000000007001}, .kind = EUnitKind::Monster, .variant = 4, .position = Position{.x = 4.0f, .y = -5.25f}, .hp = 600019, .maxHp = -700022, .level = 9, .botKind = EBotKind::Dev, .botState = EBotState::Dead}, .handingOff = true};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0104000080400000A8C0D32709008A51F5FF09020101");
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
        const auto sample = W2ZEnterZone{.head = W2ZEnterZoneHead{.zoneId = ZoneId{100004}, .x = 2.5f, .y = -3.75f}, .gatewayLinkId = 40000000077ULL, .characterClass = ECharacterClass::Mage, .level = LevelInfo{.level = 7, .exp = -700022}, .botKind = EBotKind::Offline, .mails = {MailInfo{.mailId = MailId{-9000000063001}, .title = "가10", .body = "가11", .sendUt = 12000000084001, .endUt = -13000000091001}, MailInfo{.mailId = MailId{14000000098001}, .title = "가15", .body = "가16", .sendUt = -17000000119001, .endUt = 18000000126001}}, .currencies = {CurrencyInfo{.type = ECurrencyType::Gold, .amount = 20000000140001}, CurrencyInfo{.type = ECurrencyType::Gold, .amount = 22000000154001}}, .items = {ItemInfo{.itemId = ItemId{-23000000161001}, .itemType = EItemType::Feather, .count = -2500076}, ItemInfo{.itemId = ItemId{26000000182001}, .itemType = EItemType::Feather, .count = 2800085}}, .moveRejects = 2900088};
        Tests::CheckWireBytes(sample, "A486010000002040000070C04D902F500900000002078A51F5FF010200E7793186D0F7FFFF0500EAB08031300500EAB08031312108BEF7E90A000087CC9C332DF4FFFFD15E08A1BB0C00000500EAB08031350500EAB0803136271F08E189F0FFFF310C9DF35E100000020001E162E79C301200000191B93146021400000200171B29E514EBFFFF010014DAD9FFF166C698A51700000100D5B92A0078402C00");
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
        const auto sample = Z2WGhostSync{.zoneId = ZoneId{100004}, .channel = ChannelId{515}, .tickSeq = 30000000058ULL, .sentAtUs = 4000000028001, .last = true, .units = {GhostState{.unit = UnitAppearInfo{.unitId = UnitId{6000000042001}, .kind = EUnitKind::Loot, .variant = 9, .position = Position{.x = -9.25f, .y = 10.5f}, .hp = -1100034, .maxHp = 1200037, .level = 14, .botKind = EBotKind::Offline, .botState = EBotState::Dead}, .handingOff = true}, GhostState{.unit = UnitAppearInfo{.unitId = UnitId{-17000000119001}, .kind = EUnitKind::Monster, .variant = 20, .position = Position{.x = 20.0f, .y = -21.25f}, .hp = 2200067, .maxHp = -2300070, .level = 25, .botKind = EBotKind::Dev, .botState = EBotState::Resting}, .handingOff = true}}, .events = {GhostEvent{.subject = UnitId{28000000196001}, .position = Position{.x = -29.25f, .y = 30.5f}, .visibleRange = true, .innerPacketId = 8225, .payload = {std::byte{0x21}, std::byte{0x22}, std::byte{0x23}}}, GhostEvent{.subject = UnitId{34000000238001}, .position = Position{.x = -35.75f, .y = 36.0f}, .visibleRange = true, .innerPacketId = 9767, .payload = {std::byte{0x27}, std::byte{0x28}, std::byte{0x29}}}}, .hits = {GhostHit{.attacker = UnitId{40000000280001}, .target = UnitId{-41000000287001}, .targetZone = ZoneId{4200127}, .skill = SkillId{44}, .damage = 4400133, .attackerAt = Position{.x = -45.25f, .y = 46.5f}, .targetAt = Position{.x = -47.75f, .y = 48.0f}}, GhostHit{.attacker = UnitId{-49000000343001}, .target = UnitId{50000000350001}, .targetZone = ZoneId{5100154}, .skill = SkillId{53}, .damage = -5300160, .attackerAt = Position{.x = 54.5f, .y = -55.75f}, .targetAt = Position{.x = 56.0f, .y = -57.25f}}}};
        Tests::CheckWireBytes(sample, "A486010003023AAC23FC0600000061AD9452A30300000102001104DFFB740500000209000014C100002841FE36EFFFA54F12000E010101271F08E189F0FFFF01140000A0410000AAC1039221005AE7DCFF190202010200A1BD1042771900000000EAC10000F4410121200300212223B1C1EF3DEC1E000000000FC20000104201272603002728290200C1C5CE3961240000E70E8CF1B5DAFFFFBF1640002C05244300000035C200003A4200003FC20000404227B4624C6FD3FFFF31774288792D00007AD24D00354020AFFF00005A4200005FC200006042000065C2");
    }

    TEST(WorldZoneBytesTest, W2ZGhostSync)
    {
        const auto sample = W2ZGhostSync{.zoneId = ZoneId{100004}, .channel = ChannelId{515}, .tickSeq = 30000000058ULL, .sentAtUs = 4000000028001, .last = true, .units = {GhostState{.unit = UnitAppearInfo{.unitId = UnitId{6000000042001}, .kind = EUnitKind::Loot, .variant = 9, .position = Position{.x = -9.25f, .y = 10.5f}, .hp = -1100034, .maxHp = 1200037, .level = 14, .botKind = EBotKind::Offline, .botState = EBotState::Dead}, .handingOff = true}, GhostState{.unit = UnitAppearInfo{.unitId = UnitId{-17000000119001}, .kind = EUnitKind::Monster, .variant = 20, .position = Position{.x = 20.0f, .y = -21.25f}, .hp = 2200067, .maxHp = -2300070, .level = 25, .botKind = EBotKind::Dev, .botState = EBotState::Resting}, .handingOff = true}}, .events = {GhostEvent{.subject = UnitId{28000000196001}, .position = Position{.x = -29.25f, .y = 30.5f}, .visibleRange = true, .innerPacketId = 8225, .payload = {std::byte{0x21}, std::byte{0x22}, std::byte{0x23}}}, GhostEvent{.subject = UnitId{34000000238001}, .position = Position{.x = -35.75f, .y = 36.0f}, .visibleRange = true, .innerPacketId = 9767, .payload = {std::byte{0x27}, std::byte{0x28}, std::byte{0x29}}}}, .hits = {GhostHit{.attacker = UnitId{40000000280001}, .target = UnitId{-41000000287001}, .targetZone = ZoneId{4200127}, .skill = SkillId{44}, .damage = 4400133, .attackerAt = Position{.x = -45.25f, .y = 46.5f}, .targetAt = Position{.x = -47.75f, .y = 48.0f}}, GhostHit{.attacker = UnitId{-49000000343001}, .target = UnitId{50000000350001}, .targetZone = ZoneId{5100154}, .skill = SkillId{53}, .damage = -5300160, .attackerAt = Position{.x = 54.5f, .y = -55.75f}, .targetAt = Position{.x = 56.0f, .y = -57.25f}}}};
        Tests::CheckWireBytes(sample, "A486010003023AAC23FC0600000061AD9452A30300000102001104DFFB740500000209000014C100002841FE36EFFFA54F12000E010101271F08E189F0FFFF01140000A0410000AAC1039221005AE7DCFF190202010200A1BD1042771900000000EAC10000F4410121200300212223B1C1EF3DEC1E000000000FC20000104201272603002728290200C1C5CE3961240000E70E8CF1B5DAFFFFBF1640002C05244300000035C200003A4200003FC20000404227B4624C6FD3FFFF31774288792D00007AD24D00354020AFFF00005A4200005FC200006042000065C2");
    }

    TEST(WorldZoneBytesTest, Z2WUnitOfWorkStream)
    {
        const auto sample = Z2WUnitOfWorkStream{.requestId = -1000000007001, .tasks = {TaskRecord{.kind = 515, .payload = {std::byte{0x03}, std::byte{0x04}, std::byte{0x05}}}, TaskRecord{.kind = 1029, .payload = {std::byte{0x05}, std::byte{0x06}, std::byte{0x07}}}}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF02000302030003040505040300050607");
    }
}
