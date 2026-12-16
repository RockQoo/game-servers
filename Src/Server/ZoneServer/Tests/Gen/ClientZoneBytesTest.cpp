// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/client-zone.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
// 언어 간 바이트 테스트: 구조체·패킷마다 생성기가 고른 샘플 값과 생성기가 계산한 기대 바이트(16진).
// 쓰면 이 바이트 / 이 바이트를 읽어 다시 쓰면 같은 바이트 / 한 바이트 모자라면 읽기 실패 / 고정 크기면 kWireBytes 와 같음(Tests::CheckWireBytes).
// 같은 샘플·바이트를 C# 생성 테스트(Tools/ClientTests/Gen)도 본다.
#include "Server/ZoneServer/Tests/WireBytesCheck.h"

#include "Server/Common/Gen/ClientZone.h"

namespace
{
    using namespace Common;

    TEST(ClientZoneBytesTest, Position)
    {
        const auto sample = Position{.x = -1.25f, .y = 2.5f};
        Tests::CheckWireBytes(sample, "0000A0BF00002040");
    }

    TEST(ClientZoneBytesTest, Direction)
    {
        const auto sample = Direction{.x = -1.25f, .y = 2.5f};
        Tests::CheckWireBytes(sample, "0000A0BF00002040");
    }

    TEST(ClientZoneBytesTest, UnitMove)
    {
        const auto sample = UnitMove{.unitId = UnitId{-1000000007001}, .position = Position{.x = 2.5f, .y = -3.75f}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF00002040000070C0");
    }

    TEST(ClientZoneBytesTest, UnitAppearInfo)
    {
        const auto sample = UnitAppearInfo{.unitId = UnitId{-1000000007001}, .kind = EUnitKind::Monster, .variant = 4, .position = Position{.x = 4.0f, .y = -5.25f}, .hp = 600019, .maxHp = -700022, .level = 9, .botKind = EBotKind::Dev, .botState = EBotState::Dead};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0104000080400000A8C0D32709008A51F5FF090201");
    }

    TEST(ClientZoneBytesTest, C2ZEcho)
    {
        const auto sample = C2ZEcho{.data = {std::byte{0x01}, std::byte{0x02}, std::byte{0x03}}};
        Tests::CheckWireBytes(sample, "0300010203");
    }

    TEST(ClientZoneBytesTest, C2ZChat)
    {
        const auto sample = C2ZChat{.message = "가1"};
        Tests::CheckWireBytes(sample, "0400EAB08031");
    }

    TEST(ClientZoneBytesTest, C2ZMove)
    {
        const auto sample = C2ZMove{.move = Position{.x = -1.25f, .y = 2.5f}};
        Tests::CheckWireBytes(sample, "0000A0BF00002040");
    }

    TEST(ClientZoneBytesTest, C2ZDodge)
    {
        const auto sample = C2ZDodge{.to = Position{.x = -1.25f, .y = 2.5f}};
        Tests::CheckWireBytes(sample, "0000A0BF00002040");
    }

    TEST(ClientZoneBytesTest, C2ZMailAdd)
    {
        const auto sample = C2ZMailAdd{.title = "가1", .body = "가2", .durationSec = -3000000021001};
        Tests::CheckWireBytes(sample, "0400EAB080310400EAB08032F77D108245FDFFFF");
    }

    TEST(ClientZoneBytesTest, C2ZMailDel)
    {
        const auto sample = C2ZMailDel{.mailId = MailId{-1000000007001}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF");
    }

    TEST(ClientZoneBytesTest, C2ZMailBuy)
    {
        const auto sample = C2ZMailBuy{.title = "가1", .body = "가2", .durationSec = -3000000021001, .price = 4000000028001};
        Tests::CheckWireBytes(sample, "0400EAB080310400EAB08032F77D108245FDFFFF61AD9452A3030000");
    }

    TEST(ClientZoneBytesTest, C2ZAttack)
    {
        const auto sample = C2ZAttack{.target = UnitId{-1000000007001}, .skill = SkillId{3}, .aimDir = Direction{.x = -3.75f, .y = 4.0f}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF03000070C000008040");
    }

    TEST(ClientZoneBytesTest, C2ZBotState)
    {
        const auto sample = C2ZBotState{.state = EBotState::Resting};
        Tests::CheckWireBytes(sample, "02");
    }

    TEST(ClientZoneBytesTest, C2ZPickup)
    {
        const auto sample = C2ZPickup{.loot = UnitId{-1000000007001}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF");
    }

    TEST(ClientZoneBytesTest, Z2CEcho)
    {
        const auto sample = Z2CEcho{.data = {std::byte{0x01}, std::byte{0x02}, std::byte{0x03}}};
        Tests::CheckWireBytes(sample, "0300010203");
    }

    TEST(ClientZoneBytesTest, Z2CBotStateNotify)
    {
        const auto sample = Z2CBotStateNotify{.unitId = UnitId{-1000000007001}, .botKind = EBotKind::Offline, .botState = EBotState::Hunting};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0104");
    }

    TEST(ClientZoneBytesTest, Z2CEnterZoneNotify)
    {
        const auto sample = Z2CEnterZoneNotify{.playerId = PlayerId{-1000000007001}, .zoneId = ZoneId{200007}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF470D0300");
    }

    TEST(ClientZoneBytesTest, Z2CMoveNotify)
    {
        const auto sample = Z2CMoveNotify{.moves = {UnitMove{.unitId = UnitId{-1000000007001}, .position = Position{.x = 2.5f, .y = -3.75f}}, UnitMove{.unitId = UnitId{4000000028001}, .position = Position{.x = -5.25f, .y = 6.5f}}}};
        Tests::CheckWireBytes(sample, "0200A7D45A2B17FFFFFF00002040000070C061AD9452A30300000000A8C00000D040");
    }

    TEST(ClientZoneBytesTest, Z2CAttackNotify)
    {
        const auto sample = Z2CAttackNotify{.attacker = UnitId{-1000000007001}, .target = UnitId{2000000014001}, .skill = SkillId{4}, .damage = 400013, .targetHp = -500016, .attackerAt = Position{.x = 6.5f, .y = -7.75f}, .targetAt = Position{.x = 8.0f, .y = -9.25f}, .zoneId = ZoneId{1000031}, .knockTo = Position{.x = -11.75f, .y = 12.0f}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFFB1564AA9D1010000048D1A0600D05EF8FF0000D0400000F8C000000041000014C15F420F0000003CC100004041");
    }

    TEST(ClientZoneBytesTest, Z2CAttackRejected)
    {
        const auto sample = Z2CAttackRejected{.target = UnitId{-1000000007001}, .skill = SkillId{3}, .reason = EAttackReject::TargetDead};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0304");
    }

    TEST(ClientZoneBytesTest, Z2CSkillNotify)
    {
        const auto sample = Z2CSkillNotify{.caster = UnitId{-1000000007001}, .target = UnitId{2000000014001}, .skill = SkillId{4}, .phase = ESkillPhase::CastCancel, .durationMs = -500016, .casterAt = Position{.x = 6.5f, .y = -7.75f}, .aimAt = Position{.x = 8.0f, .y = -9.25f}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFFB1564AA9D10100000401D05EF8FF0000D0400000F8C000000041000014C1");
    }

    TEST(ClientZoneBytesTest, Z2CRespawnNotify)
    {
        const auto sample = Z2CRespawnNotify{.unitId = UnitId{-1000000007001}, .position = Position{.x = 2.5f, .y = -3.75f}, .hp = 400013};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF00002040000070C08D1A0600");
    }

    TEST(ClientZoneBytesTest, Z2CLevelUpNotify)
    {
        const auto sample = Z2CLevelUpNotify{.unitId = UnitId{-1000000007001}, .level = 3, .hp = -300010, .maxHp = 400013};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF03166CFBFF8D1A0600");
    }

    TEST(ClientZoneBytesTest, Z2CMoveCorrect)
    {
        const auto sample = Z2CMoveCorrect{.position = Position{.x = -1.25f, .y = 2.5f}, .reason = EMoveReject::TooFast};
        Tests::CheckWireBytes(sample, "0000A0BF0000204004");
    }

    TEST(ClientZoneBytesTest, Z2CPlayerSnapshot)
    {
        const auto sample = Z2CPlayerSnapshot{.level = LevelInfo{.level = 2, .exp = 200007}, .currencies = {CurrencyInfo{.type = ECurrencyType::Gold, .amount = 4000000028001}, CurrencyInfo{.type = ECurrencyType::Gold, .amount = 6000000042001}}, .items = {ItemInfo{.itemId = ItemId{-7000000049001}, .templateId = 2057, .count = -900028}, ItemInfo{.itemId = ItemId{10000000070001}, .templateId = 2828, .count = 1200037}}, .totalMails = 3342, .mails = {MailInfo{.mailId = MailId{14000000098001}, .title = "가15", .body = "가16", .sendUt = -17000000119001, .endUt = 18000000126001}, MailInfo{.mailId = MailId{-19000000133001}, .title = "가20", .body = "가21", .sendUt = 22000000154001, .endUt = -23000000161001}}};
        Tests::CheckWireBytes(sample, "02470D030002000161AD9452A3030000011104DFFB74050000020097D07B2FA2F9FFFF09084444F2FF71B1734E180900000C0BA54F12000E0D0200D15E08A1BB0C00000500EAB08031350500EAB0803136271F08E189F0FFFF310C9DF35E10000077C8BD37B8EEFFFF0500EAB08032300500EAB080323191B9314602140000171B29E514EBFFFF");
    }

    TEST(ClientZoneBytesTest, Z2CUnitAppear)
    {
        const auto sample = Z2CUnitAppear{.units = {UnitAppearInfo{.unitId = UnitId{-1000000007001}, .kind = EUnitKind::Monster, .variant = 4, .position = Position{.x = 4.0f, .y = -5.25f}, .hp = 600019, .maxHp = -700022, .level = 9, .botKind = EBotKind::Dev, .botState = EBotState::Dead}, UnitAppearInfo{.unitId = UnitId{-11000000077001}, .kind = EUnitKind::Monster, .variant = 14, .position = Position{.x = 14.5f, .y = -15.75f}, .hp = 1600049, .maxHp = -1700052, .level = 19, .botKind = EBotKind::Dev, .botState = EBotState::Dead}}};
        Tests::CheckWireBytes(sample, "0200A7D45A2B17FFFFFF0104000080400000A8C0D32709008A51F5FF0902013723E7DCFEF5FFFF010E0000684100007CC1316A18002C0FE6FF130201");
    }

    TEST(ClientZoneBytesTest, Z2CUnitDisappear)
    {
        const auto sample = Z2CUnitDisappear{.unitIds = {UnitId{-1000000007001}, UnitId{2000000014001}}};
        Tests::CheckWireBytes(sample, "0200A7D45A2B17FFFFFFB1564AA9D1010000");
    }

    TEST(ClientZoneBytesTest, Z2CChatNotify)
    {
        const auto sample = Z2CChatNotify{.senderPlayerId = PlayerId{-1000000007001}, .message = "가2"};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF0400EAB08032");
    }

    TEST(ClientZoneBytesTest, Z2CTaskResult)
    {
        const auto sample = Z2CTaskResult{.errorCode = -100004, .requestPacketId = 515, .requestId = -3000000021001, .tasks = {TaskRecord{.kind = 1029, .payload = {std::byte{0x05}, std::byte{0x06}, std::byte{0x07}}}, TaskRecord{.kind = 1543, .payload = {std::byte{0x07}, std::byte{0x08}, std::byte{0x09}}}}};
        Tests::CheckWireBytes(sample, "5C79FEFF0302F77D108245FDFFFF02000504030005060707060300070809");
    }

    TEST(ClientZoneBytesTest, Z2CHpNotify)
    {
        const auto sample = Z2CHpNotify{.unitId = UnitId{-1000000007001}, .hp = 200007, .maxHp = -300010, .zoneId = ZoneId{400013}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF470D0300166CFBFF8D1A0600");
    }

    TEST(ClientZoneBytesTest, Z2CMpNotify)
    {
        const auto sample = Z2CMpNotify{.mp = -100004, .maxMp = 200007, .seq = 300010, .zoneId = ZoneId{400013}};
        Tests::CheckWireBytes(sample, "5C79FEFF470D0300EA9304008D1A0600");
    }

    TEST(ClientZoneBytesTest, C2ZNpcShopBuy)
    {
        const auto sample = C2ZNpcShopBuy{.npcId = 258, .templateId = 515, .count = -300010};
        Tests::CheckWireBytes(sample, "02010302166CFBFF");
    }

    TEST(ClientZoneBytesTest, C2ZNpcShopSell)
    {
        const auto sample = C2ZNpcShopSell{.itemId = ItemId{-1000000007001}, .count = 200007};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF470D0300");
    }

    TEST(ClientZoneBytesTest, C2ZItemUse)
    {
        const auto sample = C2ZItemUse{.itemId = ItemId{-1000000007001}};
        Tests::CheckWireBytes(sample, "A7D45A2B17FFFFFF");
    }

    TEST(ClientZoneBytesTest, Z2CNpcShopBuyResult)
    {
        const auto sample = Z2CNpcShopBuyResult{.errorCode = -100004, .npcId = 515, .templateId = 772, .count = 400013};
        Tests::CheckWireBytes(sample, "5C79FEFF030204038D1A0600");
    }

    TEST(ClientZoneBytesTest, Z2CNpcShopSellResult)
    {
        const auto sample = Z2CNpcShopSellResult{.errorCode = -100004, .itemId = ItemId{2000000014001}, .count = -300010, .gold = 4000000028001};
        Tests::CheckWireBytes(sample, "5C79FEFFB1564AA9D1010000166CFBFF61AD9452A3030000");
    }

    TEST(ClientZoneBytesTest, Z2CItemUseResult)
    {
        const auto sample = Z2CItemUseResult{.errorCode = -100004, .itemId = ItemId{2000000014001}, .templateId = 772};
        Tests::CheckWireBytes(sample, "5C79FEFFB1564AA9D10100000403");
    }
}
