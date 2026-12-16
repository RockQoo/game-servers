#include <gtest/gtest.h>

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/GatewayWorld.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Common/Src/TaskKind.h"

#include "Server/Core/Src/Packet/ByteWriter.h"

// 클라이언트(Protocol.cs)가 이 바이트를 직접 읽으므로 필드 순서·크기가 한 바이트라도 달라지면 안 된다. 기대값은
// 크기가 드러나는 타입(uint16_t, int64_t ...)으로 적는다: 패킷 쪽 필드 타입이 바뀌면 여기서 걸린다.
namespace
{
    using namespace Common;

    // 주석·상한(kMaxUnits 등)이 전제한 고정 크기. 깨지면 그 크기를 전제로 한 주석·상한을 같이 본다.
    static_assert(UnitMove::kWireBytes == 16, "Z2CMoveNotify 크기 주석(16바이트 x 256)");
    static_assert(UnitAppearInfo::kWireBytes == 29, "Z2CUnitAppear 크기 주석(29바이트 x 256)");
    static_assert(GhostState::kWireBytes == 30, "GhostSyncPacket 크기 주석(상태 30바이트)");
    static_assert(Z2CAttackNotify::kWireBytes == 53, "GhostSyncPacket 크기 주석(가장 긴 고스트 통지 53)");
    static_assert(GhostHit::kWireBytes == 41, "GhostSyncPacket 크기 주석(타격 41바이트)");
    static_assert(Z2CSkillNotify::kWireBytes == 38);
    static_assert(Z2CLevelUpNotify::kWireBytes == 17);
    static_assert(Z2CRespawnNotify::kWireBytes == 20);
    static_assert(Z2CEnterZoneNotify::kWireBytes == 12);
    static_assert(LevelInfo::kWireBytes == 5);
    static_assert(ItemInfo::kWireBytes == 14 && CurrencyInfo::kWireBytes == 9);

    // 값들을 순서대로 쓴 바이트. 문자열은 길이(uint16) + 바이트다.
    template <typename... TValues>
    [[nodiscard]] std::vector<byte> Bytes(const TValues&... values)
    {
        Core::ByteWriter writer;
        (writer << ... << values);
        return writer.TakeBuffer();
    }

    template <typename TPacket>
    [[nodiscard]] TPacket RoundTrip(const TPacket& packet)
    {
        const auto bytes = ToBytes(packet);
        TPacket parsed{};
        EXPECT_TRUE(TryFromBytes(parsed, bytes));
        return parsed;
    }

    [[nodiscard]] size_t MaxGhostNotifyBytes()
    {
        size_t longest = 0;
        GhostNotifies::ForEach([&longest]<typename TPacket>(std::type_identity<TPacket>)
        {
            longest = std::max(longest, ToBytes(TPacket{}).size());
        });
        return longest;
    }

    // 직렬화 길이가 값과 무관하게 고정인가. 기본값 크기만큼의 0xFF 바이트를 읽어 본다 -- 고정 길이(정수·실수·열거·id·bool)면
    // 읽히고 다시 쓴 길이도 같다. 문자열·목록(개수 0xFFFF)·optional·variant(있음·인덱스 0xFF)가 있으면 읽기가 실패한다.
    template <typename TPacket>
    [[nodiscard]] bool IsFixedWireSize()
    {
        const std::vector<byte> filledBytes(ToBytes(TPacket{}).size(), byte{0xFF});
        TPacket packet{};
        return TryFromBytes(packet, filledBytes) && ToBytes(packet).size() == filledBytes.size();
    }

    // 목록에 들어오면 안 되는 가변 길이 통지의 예(IsFixedWireSize 시험용).
    struct VariableLengthNotice
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitDisappear;

        UnitId unitId;
        std::vector<int32_t> values;

        SERIALIZE_FIELDS(unitId, values)
    };

    TEST(PacketFormatTest, TaskResultCarriesTaskRecords)
    {
        const Z2CTaskResult result{.errorCode = 0, .requestPacketId = 6, .requestId = 77,
                                   .tasks = {TaskRecord{.kind = 2, .payload = {byte{0xAA}, byte{0xBB}}}}};
        EXPECT_EQ(ToBytes(result), Bytes(int32_t{0}, uint16_t{6}, int64_t{77},
                                         uint16_t{1}, uint16_t{2}, uint16_t{2}, uint8_t{0xAA}, uint8_t{0xBB}));

        const auto parsed = RoundTrip(result);
        ASSERT_EQ(parsed.tasks.size(), 1u);
        EXPECT_EQ(parsed.tasks[0].payload, result.tasks[0].payload);
    }

    // 클라이언트 TaskKinds.TryRead<이름>이 같은 바이트를 읽는다.
    TEST(PacketFormatTest, TaskBodyIsNewThenPrevOfTheSameType)
    {
        static_assert(std::is_same_v<MailAddTask::ValueType, MailInfo>
                      && std::is_same_v<MailDelTask::ValueType, MailInfo>);
        static_assert(std::is_same_v<CurrencyUpdateTask::ValueType, CurrencyInfo>);
        static_assert(std::is_same_v<ItemAddTask::ValueType, ItemInfo>
                      && std::is_same_v<ItemCountTask::ValueType, ItemInfo>);
        static_assert(std::is_same_v<LevelUpdateTask::ValueType, LevelInfo>);
        static_assert(LevelUpdateTask::kTaskKind == static_cast<uint16_t>(ETaskType::LevelUpdate));

        const auto currency = MakeTaskRecord(CurrencyUpdateTask(CurrencyInfo{ECurrencyType::Gold, 150},
                                                                CurrencyInfo{ECurrencyType::Gold, 100}))
                                  .value();
        EXPECT_EQ(currency.kind, 0x0201);
        EXPECT_EQ(currency.payload, Bytes(uint8_t{1}, int64_t{150}, uint8_t{1}, int64_t{100}))
            << "종류·새 잔액 + 종류·이전 잔액 = 18";

        const auto count = MakeTaskRecord(ItemCountTask(ItemInfo{ItemId{21}, Common::ItemTemplateId{2}, 3},
                                                        ItemInfo{ItemId{21}, Common::ItemTemplateId{2}, 1}))
                               .value();
        EXPECT_EQ(count.payload,
                  Bytes(int64_t{21}, static_cast<uint16_t>(Common::ItemTemplateId{2}), int32_t{3}, int64_t{21},
                        static_cast<uint16_t>(Common::ItemTemplateId{2}), int32_t{1})) << "묶음 전체 두 번 = 28";

        const auto level =
            MakeTaskRecord(LevelUpdateTask(LevelInfo{.level = 2, .exp = 5}, LevelInfo{.level = 1, .exp = 99})).value();
        EXPECT_EQ(level.payload, Bytes(uint8_t{2}, int32_t{5}, uint8_t{1}, int32_t{99}));

        const auto mailAdd = MakeTaskRecord(MailAddTask(MailInfo{MailId{11}, "t", "b", 1000, 2000}, MailInfo::kEmpty))
                                 .value();
        EXPECT_EQ(mailAdd.payload, Bytes(int64_t{11}, std::string("t"), std::string("b"), int64_t{1000}, int64_t{2000},
                                         int64_t{0}, std::string(), std::string(), int64_t{0}, int64_t{0}))
            << "추가의 Prev 는 빈 값(kEmpty, 28바이트)";
        EXPECT_EQ(ItemInfo::kEmpty.itemId, ItemId{}) << "kEmpty = 기본 초기화";
    }

    TEST(PacketFormatTest, ReadTaskReadsTheSameTypeAndRejectsMismatch)
    {
        const auto record = MakeTaskRecord(ItemCountTask(ItemInfo{ItemId{21}, Common::ItemTemplateId{3}, 3},
                                                         ItemInfo{ItemId{21}, Common::ItemTemplateId{3}, 1}))
                                .value();
        const auto read = ReadTask<ItemCountTask>(record);
        ASSERT_TRUE(read.has_value());
        EXPECT_EQ(read->New().count, 3);
        EXPECT_EQ(read->Prev().count, 1);
        EXPECT_EQ(read->Prev().templateId, Common::ItemTemplateId{3});

        EXPECT_EQ(ReadTask<ItemAddTask>(record).error(), ETaskReadError::KindMismatch) << "같은 값 타입이어도 종류가 다르면 실패";

        auto shortRecord = record;
        shortRecord.payload.pop_back();
        EXPECT_EQ(ReadTask<ItemCountTask>(shortRecord).error(), ETaskReadError::Malformed);

        auto longRecord = record;
        longRecord.payload.push_back(byte{0});
        EXPECT_EQ(ReadTask<ItemCountTask>(longRecord).error(), ETaskReadError::TrailingBytes) << "남는 바이트도 실패";
    }

    TEST(PacketFormatTest,
         EnterZoneIsHeadThenGatewayThenClassThenLevelThenBotKindThenMailsThenCurrenciesThenItemsThenMoveRejects)
    {
        const W2ZEnterZone enter{
            .head = W2ZEnterZoneHead{.zoneId = ZoneId{2}, .x = 1.0f, .y = 2.0f},
            .gatewayLinkId = 77,
            .characterClass = ECharacterClass::Mage,
            .level = LevelInfo{.level = 5, .exp = 300},
            .botKind = EBotKind::Offline,
            .mails = {MailInfo{MailId{11}, "제목", "본문", 1000, 2000}},
            .currencies = {CurrencyInfo{ECurrencyType::Gold, 500}},
            .items = {ItemInfo{ItemId{21}, Common::ItemTemplateId{2}, 7}},
            .moveRejects = 3,
        };
        EXPECT_EQ(ToBytes(enter),
                  Bytes(uint32_t{2}, 1.0f, 2.0f, uint64_t{77}, uint8_t{2}, uint8_t{5}, int32_t{300}, uint8_t{1},
                        uint16_t{1}, int64_t{11}, std::string("제목"), std::string("본문"), int64_t{1000},
                        int64_t{2000}, uint16_t{1}, static_cast<uint8_t>(ECurrencyType::Gold), int64_t{500},
                        uint16_t{1}, int64_t{21}, static_cast<uint16_t>(Common::ItemTemplateId{2}), int32_t{7},
                        uint32_t{3}));

        const auto parsed = RoundTrip(enter);
        EXPECT_EQ(parsed.head.zoneId, ZoneId{2});
        EXPECT_EQ(parsed.gatewayLinkId, 77u);
        EXPECT_EQ(parsed.characterClass, ECharacterClass::Mage);
        EXPECT_EQ(parsed.botKind, EBotKind::Offline);
        EXPECT_EQ(parsed.level, (LevelInfo{.level = 5, .exp = 300}));
        ASSERT_EQ(parsed.mails.size(), 1u);
        EXPECT_EQ(parsed.mails[0].body, "본문");
        EXPECT_EQ(parsed.currencies[0].amount, 500);
        ASSERT_EQ(parsed.items.size(), 1u);
        EXPECT_EQ(parsed.items[0].count, 7);
        EXPECT_EQ(parsed.moveRejects, 3u);
    }

    // 클라이언트 Protocol.cs 가 이 순서로 읽는다.
    TEST(PacketFormatTest, PlayerSnapshotIsLevelCurrenciesItemsTotalThenMails)
    {
        const Z2CPlayerSnapshot snapshot{
            .level = LevelInfo{.level = 3, .exp = 42},
            .currencies = {CurrencyInfo{.type = ECurrencyType::Gold, .amount = 1234}},
            .items = {ItemInfo{.itemId = ItemId{77}, .templateId = Common::ItemTemplateId{2}, .count = 5}},
            .totalMails = 1,
            .mails = {MailInfo{.mailId = MailId{9}, .title = "t", .body = "b", .sendUt = 10, .endUt = 20}},
        };
        EXPECT_EQ(ToBytes(snapshot),
                  Bytes(uint8_t{3}, int32_t{42},
                        uint16_t{1}, static_cast<uint8_t>(ECurrencyType::Gold), int64_t{1234},
                        uint16_t{1}, int64_t{77}, static_cast<uint16_t>(Common::ItemTemplateId{2}), int32_t{5},
                        uint16_t{1},
                        uint16_t{1}, int64_t{9}, std::string("t"), std::string("b"), int64_t{10}, int64_t{20}));
    }

    TEST(PacketFormatTest, MalformedPayloadsAreRejected)
    {
        C2ZAttack attack;
        const std::array<byte, 3> tooShortBytes{};
        EXPECT_FALSE(TryFromBytes(attack, tooShortBytes));

        // 개수가 실제 원소보다 크면 실패한다(거짓 개수로 큰 할당을 일으키지 않는다).
        Z2CUnitDisappear disappear;
        EXPECT_FALSE(TryFromBytes(disappear, Bytes(uint16_t{500}, int64_t{1})));
        EXPECT_TRUE(disappear.unitIds.empty());

        // 문자열은 형식만 본다: 잘못된 UTF-8 도 읽히고, 거르는 것은 핸들러다(HandleChat, PlayerMail).
        Z2CChatNotify chat;
        ASSERT_TRUE(TryFromBytes(chat, Bytes(int64_t{1}, uint16_t{2}, uint8_t{0xC3}, uint8_t{0x28})));
        EXPECT_EQ(chat.message, std::string({static_cast<char>(0xC3), static_cast<char>(0x28)}));
    }
}
