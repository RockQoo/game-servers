#include <gtest/gtest.h>

#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ClientPackets.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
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
    static_assert(Z2CAttackNotify::kWireBytes == 45, "GhostSyncPacket 크기 주석(가장 긴 고스트 통지 45)");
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
        EXPECT_TRUE(FromBytes(parsed, bytes));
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
        const std::vector<byte> filled(ToBytes(TPacket{}).size(), byte{0xFF});
        TPacket packet{};
        return FromBytes(packet, filled) && ToBytes(packet).size() == filled.size();
    }

    // 목록에 들어오면 안 되는 가변 길이 통지의 예(IsFixedWireSize 시험용).
    struct VariableLengthNotice
    {
        static constexpr PacketId kPacketId = PacketId::Z2CUnitDisappear;

        UnitId unitId;
        std::vector<int32_t> values;

        SERIALIZE_FIELDS(unitId, values)
    };

    TEST(PacketFormatTest, UnitAppearIsCountThen29BytesPerUnit)
    {
        const Z2CUnitAppear packet{.units = {
            UnitAppearInfo{UnitId{7}, EUnitKind::Monster, uint8_t{2}, Position{1.5f, 2.5f}, 40, 60, uint8_t{0}},
            // 플레이어의 variant 는 직업, 맨 끝은 레벨(다른 클라이언트가 머리 위에 적는다).
            UnitAppearInfo{UnitId{9}, EUnitKind::Player, std::to_underlying(ECharacterClass::Mage), Position{-3.0f, 4.0f}, 90, 90, uint8_t{6},
                           EBotKind::Offline, EBotState::Hunting},
        }};

        const auto expected = Bytes(uint16_t{2},
                                    int64_t{7}, uint8_t{1}, uint8_t{2}, 1.5f, 2.5f, int32_t{40}, int32_t{60}, uint8_t{0}, uint8_t{0}, uint8_t{0},
                                    int64_t{9}, uint8_t{0}, uint8_t{2}, -3.0f, 4.0f, int32_t{90}, int32_t{90}, uint8_t{6}, uint8_t{1}, uint8_t{4});
        ASSERT_EQ(static_cast<uint8_t>(EUnitKind::Monster), 1);
        ASSERT_EQ(static_cast<uint8_t>(EUnitKind::Player), 0);
        EXPECT_EQ(ToBytes(packet), expected);
        EXPECT_EQ(expected.size(), 2u + 29u * 2u);

        const auto parsed = RoundTrip(packet);
        ASSERT_EQ(parsed.units.size(), 2u);
        EXPECT_EQ(parsed.units[1].unitId, UnitId{9});
        EXPECT_FLOAT_EQ(parsed.units[1].position.x, -3.0f);
        EXPECT_EQ(parsed.units[0].hp, 40);
        EXPECT_EQ(parsed.units[0].variant, 2);
        EXPECT_EQ(static_cast<ECharacterClass>(parsed.units[1].variant), ECharacterClass::Mage);
        EXPECT_EQ(parsed.units[1].level, 6);
    }

    // 시야 출현은 클라이언트 패킷이라 Zone -> World 릴레이 봉투 한 겹을 뺀 예산, 고스트 조각은 서버끼리 바로 가는 패킷이라 본문 상한 그대로다.
    TEST(PacketFormatTest, FullUnitAppearAndGhostSyncChunksFitInOneFrame)
    {
        const UnitAppearInfo info{UnitId{1}, EUnitKind::Player, uint8_t{1}, Position{1.0f, 2.0f}, 100, 100, uint8_t{10}};
        EXPECT_EQ(Bytes(info).size(), 29u) << "출현 정보 한 개";
        EXPECT_EQ(Bytes(GhostState{info, true}).size(), 30u) << "고스트 상태 한 개 = 출현 정보 + handingOff";

        const Z2CUnitAppear appear{.units = std::vector(Z2CUnitAppear::kMaxUnits, info)};
        EXPECT_LE(ToBytes(appear).size() + kRelayEnvelopeBytes, kMaxFrameBodyBytes);

        // 통지는 고스트 목록(GhostNotifies)에서 가장 긴 것의 크기로 채운다(목록 크기 검사는 EveryGhostNoticeFitsTheChunkBudget).
        const auto attackBytes = ToBytes(Z2CAttackNotify{UnitId{1}, UnitId{2}, SkillId{1}, 10, 90});
        const GhostEvent event{UnitId{2}, Position{1.0f, 2.0f}, true, static_cast<uint16_t>(Z2CAttackNotify::kPacketId),
                               std::vector<byte>(MaxGhostNotifyBytes())};
        const GhostHit hit{UnitId{1}, UnitId{2}, ZoneId{2}, SkillId{1}, 10, Position{1.0f, 2.0f}, Position{3.0f, 4.0f}};
        EXPECT_EQ(attackBytes.size(), 45u);
        EXPECT_EQ(Bytes(event).size(), 21u + MaxGhostNotifyBytes()) << "통지 하나 = 머리 21바이트 + 본문";
        EXPECT_EQ(Bytes(hit).size(), 41u) << "타격 하나";

        const Z2WGhostSync full{
            .zoneId = ZoneId{1},
            .channel = kFirstChannel,
            .last = true,
            .units = std::vector(Z2WGhostSync::kMaxUnits, GhostState{info, false}),
            .events = std::vector(Z2WGhostSync::kMaxEvents, event),
            .hits = std::vector(Z2WGhostSync::kMaxHits, hit),
        };
        EXPECT_LE(ToBytes(full).size(), kMaxFrameBodyBytes);
    }

    // GhostSyncPacket 의 kMaxEvents 는 "통지 최대 66바이트(머리 21 + 공격 통지 45)"로 정했다(world-zone.yml).
    // 목록의 통지는 모두 고정 길이라 기본값으로 직렬화한 크기가 곧 그 통지의 크기다.
    TEST(PacketFormatTest, EveryGhostNoticeFitsTheChunkBudget)
    {
        size_t count = 0;
        GhostNotifies::ForEach([&count]<typename TPacket>(std::type_identity<TPacket>)
        {
            ++count;
            EXPECT_EQ(DirectionOf(TPacket::kPacketId), EPacketDirection::Z2C) << "클라이언트에게 가는 통지만 넘긴다";
            EXPECT_LE(ToBytes(TPacket{}).size(), 45u) << static_cast<uint16_t>(TPacket::kPacketId) << " 번 통지가 공격 통지(45)보다 길다";
        });
        EXPECT_EQ(count, 5u) << "공격·부활·시전/투사체·레벨 업·봇 상태";
        EXPECT_EQ(MaxGhostNotifyBytes(), 45u) << "주석의 최대(공격 통지 45)와 같다";
        EXPECT_TRUE(GhostNotifies::Contains(PacketId::Z2CLevelUpNotify));
        EXPECT_FALSE(GhostNotifies::Contains(PacketId::Z2CUnitDisappear));
    }

    // 위 크기 검사는 고정 길이에 기댄다: 가변 길이 통지는 빈 목록으로 재면 45 이하라 크기 검사를 그냥 통과한다.
    TEST(PacketFormatTest, EveryGhostNoticeIsFixedLength)
    {
        GhostNotifies::ForEach([]<typename TPacket>(std::type_identity<TPacket>)
        {
            EXPECT_TRUE(IsFixedWireSize<TPacket>()) << static_cast<uint16_t>(TPacket::kPacketId)
                                                    << " 번 통지가 가변 길이다 -- 고스트 조각 예산(kMaxEvents)을 다시 정해야 한다";
        });

        // 확인 방법이 가변 길이를 실제로 잡는지: 크기 검사(45 이하)는 통과하지만 고정 길이 검사에서 걸린다.
        EXPECT_LE(ToBytes(VariableLengthNotice{}).size(), 45u) << "기본값(빈 목록)으로 재면 크기 검사로는 못 잡는다";
        EXPECT_GT(ToBytes(VariableLengthNotice{.values = std::vector<int32_t>(32, 1)}).size(), 45u);
        EXPECT_FALSE(IsFixedWireSize<VariableLengthNotice>());
    }

    // 클라이언트 Packets.TryReadLevelUp 과 같아야 한다.
    TEST(PacketFormatTest, LevelUpNotifyIs17BytesAndLevelInfoIs5)
    {
        const Z2CLevelUpNotify notify{.unitId = UnitId{42}, .level = 3, .hp = 180, .maxHp = 180};
        const auto expected = Bytes(int64_t{42}, uint8_t{3}, int32_t{180}, int32_t{180});
        EXPECT_EQ(ToBytes(notify), expected);
        EXPECT_EQ(expected.size(), 17u);
        EXPECT_EQ(RoundTrip(notify).level, 3);
        EXPECT_EQ(static_cast<uint16_t>(PacketId::Z2CLevelUpNotify), 1015);

        EXPECT_EQ(Bytes(LevelInfo{.level = 2, .exp = 37}), Bytes(uint8_t{2}, int32_t{37})) << "LevelInfo 는 5바이트";
        EXPECT_EQ(static_cast<uint16_t>(ETaskType::LevelUpdate), 0x0401) << "클라이언트 TaskKinds.LevelUpdate 와 같은 값";

        Z2CLevelUpNotify cut{};
        EXPECT_FALSE(FromBytes(cut, std::span(expected).first(16))) << "모자란 바이트는 거절";
    }

    TEST(PacketFormatTest, UnitDisappearIsCountThenIds)
    {
        const Z2CUnitDisappear packet{.unitIds = {UnitId{1}, UnitId{-2}, UnitId{3}}};
        EXPECT_EQ(ToBytes(packet), Bytes(uint16_t{3}, int64_t{1}, int64_t{-2}, int64_t{3}));
        EXPECT_EQ(RoundTrip(packet).unitIds, packet.unitIds);
    }

    TEST(PacketFormatTest, NotifiesCarryPlayerIdNotSessionId)
    {
        const Z2CEnterZoneNotify enter{.playerId = PlayerId{123456789}, .zoneId = ZoneId{3}};
        EXPECT_EQ(ToBytes(enter), Bytes(int64_t{123456789}, uint32_t{3}));

        const Z2CChatNotify chat{.senderPlayerId = PlayerId{42}, .message = "안녕 hello"};
        EXPECT_EQ(ToBytes(chat), Bytes(int64_t{42}, std::string("안녕 hello")));
        EXPECT_EQ(RoundTrip(chat).message, chat.message);
    }

    TEST(PacketFormatTest, FixedNotifiesWriteFieldsWithoutPadding)
    {
        // 이동 통지는 개수(uint16) + [unitId, x, y] 목록이다(클라이언트 Packets.TryReadMoves 와 같아야 한다).
        const Z2CMoveNotify moves{.moves = {UnitMove{.unitId = UnitId{5}, .position = Position{1.0f, 2.0f}},
                                            UnitMove{.unitId = UnitId{9}, .position = Position{-3.0f, 4.5f}}}};
        EXPECT_EQ(ToBytes(moves), Bytes(uint16_t{2}, int64_t{5}, 1.0f, 2.0f, int64_t{9}, -3.0f, 4.5f));
        EXPECT_EQ(RoundTrip(moves).moves.size(), 2u);

        // 공격 통지는 앞 25바이트(누가·누구를·기술·피해·남은 HP) 뒤에 서버가 판정에 쓴 두 위치(클라이언트 TryReadAttackPositions), 그 뒤 판정한 존.
        const Z2CAttackNotify attack{.attacker = UnitId{1}, .target = UnitId{2}, .skill = SkillId{4},
                                     .damage = 30, .targetHp = 70, .attackerAt = Position{1.5f, 2.5f},
                                     .targetAt = Position{-3.0f, 4.0f}, .zoneId = ZoneId{3}};
        EXPECT_EQ(ToBytes(attack), Bytes(int64_t{1}, int64_t{2}, SkillId{4}.Value(),
                                         int32_t{30}, int32_t{70}, 1.5f, 2.5f, -3.0f, 4.0f, uint32_t{3}));

        const Z2CAttackRejected rejected{.target = UnitId{2}, .skill = SkillId{1}, .reason = EAttackReject::OutOfRange};
        EXPECT_EQ(ToBytes(rejected), Bytes(int64_t{2}, SkillId{1}.Value(),
                                           static_cast<uint8_t>(EAttackReject::OutOfRange)));

        EXPECT_EQ(ToBytes(Z2CRespawnNotify{.unitId = UnitId{9}, .position = Position{3.0f, 4.0f}, .hp = 60}),
                  Bytes(int64_t{9}, 3.0f, 4.0f, int32_t{60}));
    }

    // 클라이언트 Packets.TryReadSkillNotify 와 같아야 한다.
    TEST(PacketFormatTest, SkillNotifyIs38BytesAndRoundTrips)
    {
        ASSERT_EQ(static_cast<uint8_t>(ESkillPhase::CastStart), 0);
        ASSERT_EQ(static_cast<uint8_t>(ESkillPhase::CastCancel), 1);
        ASSERT_EQ(static_cast<uint8_t>(ESkillPhase::Launch), 2);
        ASSERT_EQ(static_cast<uint8_t>(EAttackReject::Casting), 7) << "클라이언트 거절 이유 표와 같은 번호";

        const Z2CSkillNotify notify{.caster = UnitId{11}, .target = UnitId{-22}, .skill = SkillId{5}, .phase = ESkillPhase::Launch,
                                    .durationMs = 375, .casterAt = Position{1.0f, -2.0f}, .aimAt = Position{7.5f, 8.25f}};
        const auto expected = Bytes(int64_t{11}, int64_t{-22}, uint8_t{5}, uint8_t{2}, int32_t{375}, 1.0f, -2.0f, 7.5f, 8.25f);
        EXPECT_EQ(ToBytes(notify), expected);
        EXPECT_EQ(expected.size(), 38u);

        const auto parsed = RoundTrip(notify);
        EXPECT_EQ(parsed.caster, UnitId{11});
        EXPECT_EQ(parsed.target, UnitId{-22});
        EXPECT_EQ(parsed.skill, SkillId{5});
        EXPECT_EQ(parsed.phase, ESkillPhase::Launch);
        EXPECT_EQ(parsed.durationMs, 375);
        EXPECT_FLOAT_EQ(parsed.casterAt.y, -2.0f);
        EXPECT_FLOAT_EQ(parsed.aimAt.y, 8.25f);

        // 자기 효과(반사 처치) 켜짐: 같은 38바이트, 단계 3, 대상 0, 시간 = 지속(Docs/farming.html).
        ASSERT_EQ(static_cast<uint8_t>(ESkillPhase::EffectStart), 3);
        const Z2CSkillNotify effect{.caster = UnitId{11}, .target = UnitId{}, .skill = SkillId{7}, .phase = ESkillPhase::EffectStart,
                                    .durationMs = 15000, .casterAt = Position{1.0f, -2.0f}, .aimAt = Position{1.0f, -2.0f}};
        EXPECT_EQ(ToBytes(effect), Bytes(int64_t{11}, int64_t{0}, uint8_t{7}, uint8_t{3}, int32_t{15000}, 1.0f, -2.0f, 1.0f, -2.0f));
        EXPECT_EQ(RoundTrip(effect).phase, ESkillPhase::EffectStart);

        Z2CSkillNotify cut{};
        EXPECT_FALSE(FromBytes(cut, std::span(expected).first(37))) << "모자란 바이트는 거절";
        EXPECT_EQ(static_cast<uint16_t>(PacketId::Z2CSkillNotify), 1014);
    }

    TEST(PacketFormatTest, LoginResultWritesErrorCodeAsInt32)
    {
        const W2CLogin packet{.errorCode = EErrorCode::LoginWrongPassword, .playerId = 123456789,
                              .playerName = "tester"};
        EXPECT_EQ(ToBytes(packet), Bytes(static_cast<int32_t>(EErrorCode::LoginWrongPassword), int64_t{123456789},
                                         std::string("tester"), uint8_t{0}, uint8_t{1}, int32_t{0}));
        EXPECT_EQ(RoundTrip(packet).errorCode, EErrorCode::LoginWrongPassword);
    }

    // "직업을 골라라"는 오류 코드 307 이다(클라이언트 ErrorText·직업 선택 화면이 이 값을 본다).
    TEST(PacketFormatTest, LoginCarriesTheClassAfterTheStrings)
    {
        const C2WLogin login{.playerName = "새이름", .password = "pw", .characterClass = ECharacterClass::Mage};
        EXPECT_EQ(ToBytes(login), Bytes(std::string("새이름"), std::string("pw"), uint8_t{2}));
        EXPECT_EQ(RoundTrip(login).characterClass, ECharacterClass::Mage);

        const W2CLogin result{.errorCode = EErrorCode::Success, .playerId = 77, .playerName = "새이름",
                              .characterClass = ECharacterClass::Knight, .level = LevelInfo{.level = 4, .exp = 120}};
        EXPECT_EQ(ToBytes(result), Bytes(int32_t{0}, int64_t{77}, std::string("새이름"), uint8_t{1}, uint8_t{4}, int32_t{120}));
        EXPECT_EQ(RoundTrip(result).characterClass, ECharacterClass::Knight);
        EXPECT_EQ(RoundTrip(result).level, (LevelInfo{.level = 4, .exp = 120}));

        EXPECT_EQ(static_cast<int32_t>(EErrorCode::LoginClassRequired), 307);
        EXPECT_EQ(static_cast<uint8_t>(ECharacterClass::Knight), 1);
        EXPECT_EQ(static_cast<uint8_t>(ECharacterClass::Mage), 2);

        // 옛 클라이언트(직업 바이트 없음)의 요청은 형식 오류로 거절된다(모자란 바이트).
        C2WLogin parsed{};
        EXPECT_FALSE(FromBytes(parsed, Bytes(std::string("이름"), std::string("pw"))));
    }

    TEST(PacketFormatTest, FixedRequestsKeepTheirLayout)
    {
        EXPECT_EQ(ToBytes(C2ZMove{.move = Position{10.0f, -20.0f}}), Bytes(10.0f, -20.0f));

        const C2ZMailDel del{.mailId = MailId{987654321}};
        EXPECT_EQ(ToBytes(del), Bytes(int64_t{987654321}));
        EXPECT_EQ(RoundTrip(del).mailId, del.mailId);

        const C2ZAttack attack{.target = UnitId{55}, .skill = SkillId{4}};
        EXPECT_EQ(ToBytes(attack), Bytes(int64_t{55}, SkillId{4}.Value()));
        const auto parsed = RoundTrip(attack);
        EXPECT_EQ(parsed.target, UnitId{55});
        EXPECT_EQ(parsed.skill, SkillId{4});
    }

    TEST(PacketFormatTest, StringRequestsAreLengthPrefixed)
    {
        const C2WLogin login{.playerName = "이름", .password = "pw"};
        EXPECT_EQ(ToBytes(login), Bytes(std::string("이름"), std::string("pw"), uint8_t{0}));
        EXPECT_EQ(RoundTrip(login).password, "pw");

        EXPECT_EQ(ToBytes(C2ZChat{.message = "안녕"}), Bytes(std::string("안녕")));

        const C2ZMailBuy buy{.title = "제목", .body = "본문", .durationSec = 3600, .price = 100};
        EXPECT_EQ(ToBytes(buy), Bytes(std::string("제목"), std::string("본문"), int64_t{3600}, int64_t{100}));
        EXPECT_EQ(RoundTrip(buy).price, 100);

        const C2ZMailAdd add{.title = "t", .body = "b", .durationSec = 60};
        EXPECT_EQ(ToBytes(add), Bytes(std::string("t"), std::string("b"), int64_t{60}));
    }

    TEST(PacketFormatTest, EchoDataIsCountThenBytes)
    {
        const C2ZEcho echo{.data = {byte{1}, byte{2}, byte{3}}};
        EXPECT_EQ(ToBytes(echo), Bytes(uint16_t{3}, uint8_t{1}, uint8_t{2}, uint8_t{3}));
        EXPECT_EQ(RoundTrip(echo).data, echo.data);
    }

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

    // 클라이언트 TaskKinds.TryRead<이름>이 같은 바이트를 읽는다(ClientTests TaskReadTests 의 바이트와 같다).
    TEST(PacketFormatTest, TaskBodyIsNewThenPrevOfTheSameType)
    {
        static_assert(std::is_same_v<MailAddTask::ValueType, MailInfo> && std::is_same_v<MailDelTask::ValueType, MailInfo>);
        static_assert(std::is_same_v<CurrencyUpdateTask::ValueType, CurrencyInfo>);
        static_assert(std::is_same_v<ItemAddTask::ValueType, ItemInfo> && std::is_same_v<ItemCountTask::ValueType, ItemInfo>);
        static_assert(std::is_same_v<LevelUpdateTask::ValueType, LevelInfo>);
        static_assert(LevelUpdateTask::kTaskKind == static_cast<uint16_t>(ETaskType::LevelUpdate));

        const auto currency = MakeTaskRecord(CurrencyUpdateTask(CurrencyInfo{ECurrencyType::Gold, 150}, CurrencyInfo{ECurrencyType::Gold, 100})).value();
        EXPECT_EQ(currency.kind, 0x0201);
        EXPECT_EQ(currency.payload, Bytes(uint8_t{1}, int64_t{150}, uint8_t{1}, int64_t{100})) << "종류·새 잔액 + 종류·이전 잔액 = 18";

        const auto count = MakeTaskRecord(ItemCountTask(ItemInfo{ItemId{21}, Common::ItemTemplateId{2}, 3}, ItemInfo{ItemId{21}, Common::ItemTemplateId{2}, 1})).value();
        EXPECT_EQ(count.payload, Bytes(int64_t{21}, static_cast<uint16_t>(Common::ItemTemplateId{2}), int32_t{3},
                                       int64_t{21}, static_cast<uint16_t>(Common::ItemTemplateId{2}), int32_t{1})) << "묶음 전체 두 번 = 28";

        const auto level = MakeTaskRecord(LevelUpdateTask(LevelInfo{.level = 2, .exp = 5}, LevelInfo{.level = 1, .exp = 99})).value();
        EXPECT_EQ(level.payload, Bytes(uint8_t{2}, int32_t{5}, uint8_t{1}, int32_t{99}));

        const auto mailAdd = MakeTaskRecord(MailAddTask(MailInfo{MailId{11}, "t", "b", 1000, 2000}, MailInfo::kEmpty)).value();
        EXPECT_EQ(mailAdd.payload, Bytes(int64_t{11}, std::string("t"), std::string("b"), int64_t{1000}, int64_t{2000},
                                         int64_t{0}, std::string(), std::string(), int64_t{0}, int64_t{0}))
            << "추가의 Prev 는 빈 값(kEmpty, 28바이트)";
        EXPECT_EQ(ItemInfo::kEmpty.itemId, ItemId{}) << "kEmpty = 기본 초기화";
    }

    TEST(PacketFormatTest, ReadTaskReadsTheSameTypeAndRejectsMismatch)
    {
        const auto record = MakeTaskRecord(ItemCountTask(ItemInfo{ItemId{21}, Common::ItemTemplateId{3}, 3}, ItemInfo{ItemId{21}, Common::ItemTemplateId{3}, 1})).value();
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

    // 잘린 바이트도 빈 본문도 내지 않는다: 부른 쪽(ZoneUnitOfWork)이 이 코드로 작업 단위를 롤백한다
    // (ZoneFlowTest.TaskWriteFailureRollsBackTheWholeUnitOfWork).
    TEST(PacketFormatTest, MakeTaskRecordFailsWhenWriteFails)
    {
        const MailInfo tooLong{MailId{1}, std::string(70000, 'T'), "b", 1, 2};
        const auto record = MakeTaskRecord(MailAddTask(tooLong, MailInfo::kEmpty));
        ASSERT_FALSE(record.has_value()) << "잘린 본문을 싣지 않는다";
        EXPECT_EQ(record.error(), EErrorCode::TaskWriteFailed);
    }

    // 한 통 더면 넘으므로 콘텐츠가 이 상한으로 나눠 보낸다.
    TEST(PacketFormatTest, MailTaskLimitFitsOneFrame)
    {
        const MailInfo full{MailId{1}, std::string(MailInfo::kMaxTitleBytes, 'T'), std::string(MailInfo::kMaxBodyBytes, 'B'), 1, 2};
        EXPECT_EQ(Bytes(full).size(), kMaxMailInfoBytes);
        const auto worst = MakeTaskRecord(MailDelTask(full, full)).value();
        Core::ByteWriter one;
        one << worst;
        EXPECT_EQ(one.TakeBuffer().size(), kMaxMailTaskBytes);

        const auto frameBytes = [&](const size_t taskCount)
        {
            const Z2CTaskResult result{.errorCode = 0, .requestPacketId = 0, .requestId = 1,
                                       .tasks = std::vector<TaskRecord>(taskCount, worst)};
            const Z2WUnitOfWorkStream stream{.requestId = 1, .tasks = result.tasks};
            return std::max(ToBytes(result).size(), ToBytes(stream).size()) + kPlayerStreamEnvelopeBytes;
        };
        EXPECT_LE(frameBytes(kMaxMailTasksPerUnitOfWork), kMaxFrameBodyBytes);
        EXPECT_GT(frameBytes(kMaxMailTasksPerUnitOfWork + 1), kMaxFrameBodyBytes);
    }

    TEST(PacketFormatTest, EnterZoneIsHeadThenGatewayThenClassThenLevelThenBotKindThenMailsThenCurrenciesThenItemsThenMoveRejects)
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
        EXPECT_EQ(ToBytes(enter), Bytes(uint32_t{2}, 1.0f, 2.0f, uint64_t{77}, uint8_t{2}, uint8_t{5}, int32_t{300}, uint8_t{1},
                                        uint16_t{1}, int64_t{11}, std::string("제목"), std::string("본문"),
                                        int64_t{1000}, int64_t{2000},
                                        uint16_t{1}, static_cast<uint8_t>(ECurrencyType::Gold), int64_t{500},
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

    TEST(PacketFormatTest, PickupIsTheLootUnitId)
    {
        EXPECT_EQ(ToBytes(C2ZPickup{.loot = UnitId{99}}), Bytes(int64_t{99}));
    }

    TEST(PacketFormatTest, RelayEnvelopeIsFixedHeadThenRestAsIs)
    {
        const std::array inner{byte{7}, byte{8}};
        const auto wrapped = WrapRelay(42, 3, inner);
        EXPECT_EQ(wrapped, Bytes(uint64_t{42}, uint16_t{3}, uint8_t{7}, uint8_t{8}));
        EXPECT_EQ(wrapped.size(), kRelayEnvelopeBytes + inner.size());

        const auto view = UnwrapRelay(wrapped);
        ASSERT_TRUE(view.has_value());
        EXPECT_EQ(view->envelope.clientSessionId, 42u);
        EXPECT_EQ(view->innerPayload.size(), 2u);

        EXPECT_FALSE(UnwrapRelay(std::span(wrapped).first(kRelayEnvelopeBytes - 1)).has_value());
    }

    TEST(PacketFormatTest, PlayerStreamIsPlayerSessionInnerIdThenRestAsIs)
    {
        // 퇴장 지시 본문은 이유 1바이트뿐이다(누구인지는 봉투가 말한다).
        EXPECT_EQ(ToBytes(W2ZLeaveZone{.reason = ELeaveReason::Handoff}), Bytes(uint8_t{1}));
        W2ZLeaveZone leave;
        const auto disconnect = Bytes(uint8_t{0});
        EXPECT_TRUE(FromBytes(leave, disconnect));
        EXPECT_EQ(leave.reason, ELeaveReason::Disconnect);
        EXPECT_FALSE(FromBytes(leave, std::span<const byte>{}));

        const auto inner = ToBytes(Z2WLeaveZoneDone{.zoneId = ZoneId{4}});
        const auto wrapped = WrapPlayerStream(9, 5, static_cast<uint16_t>(PacketId::Z2WLeaveZoneDone), inner);
        EXPECT_EQ(wrapped, Bytes(int64_t{9}, uint64_t{5}, static_cast<uint16_t>(PacketId::Z2WLeaveZoneDone),
                                 uint32_t{4}));

        Z2WPlayerStream stream;
        ASSERT_TRUE(stream.Parse(wrapped));
        EXPECT_EQ(stream.envelope.playerId, 9);
        EXPECT_EQ(stream.envelope.clientSessionId, 5u);
        EXPECT_EQ(stream.innerPayload.size(), inner.size());

        EXPECT_FALSE(stream.Parse(std::span(wrapped).first(sizeof(int64_t) + kRelayEnvelopeBytes - 1)));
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

    TEST(PacketFormatTest, PlayerSnapshotKeepsNewestMailsThatFitInOneFrame)
    {
        Z2CPlayerSnapshot snapshot{.currencies = {CurrencyInfo{.type = ECurrencyType::Gold, .amount = 1}}};
        // 꽉 찬 우편 한 통이 1180바이트라 1000통(약 1.18MB)이면 프레임 본문 상한(1MB)을 넘는다.
        for (int64_t id = 1000; id >= 1; --id)   // 최신부터(MailModel::Snapshot 순서)
        {
            snapshot.mails.push_back(MailInfo{.mailId = MailId{id}, .title = std::string(MailInfo::kMaxTitleBytes, 'x'),
                                              .body = std::string(MailInfo::kMaxBodyBytes, 'y'), .sendUt = 1, .endUt = 2});
        }

        FitSnapshotMails(snapshot);

        EXPECT_EQ(snapshot.totalMails, 1000);
        ASSERT_FALSE(snapshot.mails.empty());
        EXPECT_LT(snapshot.mails.size(), 1000u);
        EXPECT_EQ(snapshot.mails.front().mailId, MailId{1000});
        EXPECT_LE(ToBytes(snapshot).size() + kRelayEnvelopeBytes, kMaxFrameBodyBytes);
    }

    // 우편 합이 예산에 꼭 맞으면 다 남고, 1바이트 넘으면 한 통 잘린다(고정 바이트를 하나라도 덜 세면 넘친다).
    TEST(PacketFormatTest, PlayerSnapshotMailBudgetIsExact)
    {
        Z2CPlayerSnapshot base{.level = {.level = 3, .exp = 4}, .currencies = {CurrencyInfo{.type = ECurrencyType::Gold, .amount = 1}}};
        base.totalMails = 1;   // 자르기 뒤 값과 크기가 같은 자리(uint16)
        const size_t budget = kMaxFrameBodyBytes - kRelayEnvelopeBytes - ToBytes(base).size();
        Core::ByteWriter one;
        one << MailInfo{};
        const size_t overhead = one.Size();

        for (const size_t extra : {size_t{0}, size_t{1}})
        {
            Z2CPlayerSnapshot snapshot = base;
            size_t remaining = budget + extra;
            int64_t id = 100000;
            while (remaining > 0)
            {
                const size_t bodyBytes = remaining >= 2 * (overhead + 1024) ? 1024 : remaining - overhead;
                snapshot.mails.push_back(MailInfo{.mailId = MailId{id--}, .body = std::string(bodyBytes, 'y')});
                remaining -= overhead + bodyBytes;
            }
            const size_t total = snapshot.mails.size();

            FitSnapshotMails(snapshot);
            EXPECT_EQ(snapshot.mails.size(), extra == 0 ? total : total - 1) << "extra=" << extra;
            EXPECT_LE(ToBytes(snapshot).size() + kRelayEnvelopeBytes, kMaxFrameBodyBytes) << "extra=" << extra;
        }
    }

    TEST(PacketFormatTest, PlayerSnapshotKeepsEveryMailWhenTheyFit)
    {
        Z2CPlayerSnapshot snapshot{.mails = {MailInfo{.mailId = MailId{2}, .title = "a"}, MailInfo{.mailId = MailId{1}, .title = "b"}}};
        FitSnapshotMails(snapshot);
        EXPECT_EQ(snapshot.totalMails, 2);
        EXPECT_EQ(snapshot.mails.size(), 2u);
    }

    TEST(PacketFormatTest, MalformedPayloadsAreRejected)
    {
        C2ZAttack attack;
        const std::array<byte, 3> tooShort{};
        EXPECT_FALSE(FromBytes(attack, tooShort));

        // 개수가 실제 원소보다 크면 실패한다(거짓 개수로 큰 할당을 일으키지 않는다).
        Z2CUnitDisappear disappear;
        EXPECT_FALSE(FromBytes(disappear, Bytes(uint16_t{500}, int64_t{1})));
        EXPECT_TRUE(disappear.unitIds.empty());

        // 문자열은 형식만 본다: 잘못된 UTF-8 도 읽히고, 거르는 것은 핸들러다(HandleChat, PlayerMail).
        Z2CChatNotify chat;
        ASSERT_TRUE(FromBytes(chat, Bytes(int64_t{1}, uint16_t{2}, uint8_t{0xC3}, uint8_t{0x28})));
        EXPECT_EQ(chat.message, std::string({static_cast<char>(0xC3), static_cast<char>(0x28)}));
    }
}
