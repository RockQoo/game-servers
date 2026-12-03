#include <gtest/gtest.h>

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ClientPackets.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/BinaryWriter.h"

// SERIALIZE_FIELDS 로 바꾼 패킷이 **예전 손 직렬화와 같은 바이트**를 내는지. 클라이언트(Protocol.cs)가 그 바이트를
// 읽으므로 한 바이트라도 달라지면 안 된다. 기대값은 예전 Serialize() 와 같은 순서로 BinaryWriter 로 만든다.
namespace
{
    using namespace Common;

    [[nodiscard]] std::vector<byte> Expected(const auto& build)
    {
        Core::BinaryWriter writer;
        build(writer);
        return writer.MoveBuffer();
    }

    template <typename TPacket>
    [[nodiscard]] TPacket RoundTrip(const TPacket& packet)
    {
        const auto bytes = ToBytes(packet);
        TPacket parsed{};
        EXPECT_TRUE(FromBytes(parsed, bytes));
        return parsed;
    }

    TEST(PacketFormatTest, UnitAppearIsCountThen25BytesPerUnit)
    {
        Z2CUnitAppear packet;
        packet.units.push_back(UnitAppearInfo{UnitId{7}, EUnitKind::Monster, Position{1.5f, 2.5f}, 40, 60});
        packet.units.push_back(UnitAppearInfo{UnitId{9}, EUnitKind::Player, Position{-3.0f, 4.0f}, 100, 100});

        const auto expected = Expected([&](Core::BinaryWriter& writer) {
            writer.Write(uint16_t{2});
            for (const auto& unit : packet.units)
            {
                writer.Write(unit);   // 예전 방식: 고정 레이아웃 그대로
            }
        });
        EXPECT_EQ(ToBytes(packet), expected);
        EXPECT_EQ(expected.size(), 2u + 25u * 2u);

        const auto parsed = RoundTrip(packet);
        ASSERT_EQ(parsed.units.size(), 2u);
        EXPECT_EQ(parsed.units[1].unitId, UnitId{9});
        EXPECT_FLOAT_EQ(parsed.units[1].position.x, -3.0f);
        EXPECT_EQ(parsed.units[0].hp, 40);
    }

    TEST(PacketFormatTest, UnitDisappearIsCountThenIds)
    {
        Z2CUnitDisappear packet;
        packet.unitIds = {UnitId{1}, UnitId{-2}, UnitId{3}};
        const auto expected = Expected([&](Core::BinaryWriter& writer) {
            writer.Write(uint16_t{3});
            for (const auto unitId : packet.unitIds)
            {
                writer.Write(unitId);
            }
        });
        EXPECT_EQ(ToBytes(packet), expected);
        EXPECT_EQ(RoundTrip(packet).unitIds, packet.unitIds);
    }

    TEST(PacketFormatTest, ChatNotifyIsSenderThenLengthPrefixedText)
    {
        Z2CChatNotify packet;
        packet.Set(42, "안녕 hello");
        const auto expected = Expected([&](Core::BinaryWriter& writer) {
            writer.Write(packet.senderSessionId);
            writer.WriteString(packet.message);
        });
        EXPECT_EQ(ToBytes(packet), expected);
        EXPECT_EQ(RoundTrip(packet).message, packet.message);
    }

    TEST(PacketFormatTest, LoginResultWritesErrorCodeAsInt32)
    {
        W2CLogin packet;
        packet.Set(EErrorCode::LoginWrongPassword, 123456789, "tester");
        const auto expected = Expected([&](Core::BinaryWriter& writer) {
            writer.Write(static_cast<int32_t>(packet.errorCode));
            writer.Write(packet.playerId);
            writer.WriteString(packet.playerName);
        });
        EXPECT_EQ(ToBytes(packet), expected);
        EXPECT_EQ(RoundTrip(packet).errorCode, EErrorCode::LoginWrongPassword);
    }

    TEST(PacketFormatTest, FixedRequestsKeepTheirLayout)
    {
        C2ZMove move;
        move.move = Position{10.0f, -20.0f};
        EXPECT_EQ(ToBytes(move), Expected([&](Core::BinaryWriter& writer) { writer.Write(move.move); }));

        C2ZMailDel del;
        del.mailId = MailId{987654321};
        EXPECT_EQ(ToBytes(del), Expected([&](Core::BinaryWriter& writer) { writer.Write(del.mailId); }));
        EXPECT_EQ(RoundTrip(del).mailId, del.mailId);

        C2ZAttack attack;
        attack.target = UnitId{55};
        attack.skill = ESkill::Ranged;
        EXPECT_EQ(ToBytes(attack), Expected([&](Core::BinaryWriter& writer) {
            writer.Write(attack.target);
            writer.Write(attack.skill);
        }));
        const auto parsed = RoundTrip(attack);
        EXPECT_EQ(parsed.target, UnitId{55});
        EXPECT_EQ(parsed.skill, ESkill::Ranged);
    }

    TEST(PacketFormatTest, StringRequestsKeepTheirLayout)
    {
        C2WLogin login;
        login.Set("이름", "pw");
        EXPECT_EQ(ToBytes(login), Expected([&](Core::BinaryWriter& writer) {
            writer.WriteString(login.playerName);
            writer.WriteString(login.password);
        }));
        EXPECT_EQ(RoundTrip(login).password, "pw");

        C2ZChat chat;
        chat.message = "안녕";
        EXPECT_EQ(ToBytes(chat), Expected([&](Core::BinaryWriter& writer) { writer.WriteString(chat.message); }));

        C2ZMailBuy buy;
        buy.title = "제목";
        buy.body = "본문";
        buy.durationSec = 3600;
        buy.price = 100;
        EXPECT_EQ(ToBytes(buy), Expected([&](Core::BinaryWriter& writer) {
            writer.WriteString(buy.title);
            writer.WriteString(buy.body);
            writer.Write(buy.durationSec);
            writer.Write(buy.price);
        }));
        EXPECT_EQ(RoundTrip(buy).price, 100);

        C2ZMailAdd add;
        add.title = "t";
        add.body = "b";
        add.durationSec = 60;
        EXPECT_EQ(ToBytes(add), Expected([&](Core::BinaryWriter& writer) {
            writer.WriteString(add.title);
            writer.WriteString(add.body);
            writer.Write(add.durationSec);
        }));
    }

    TEST(PacketFormatTest, MailAndCurrencyInfoKeepTheTaskStreamLayout)
    {
        const MailInfo mail{MailId{11}, "제목", "본문", 1000, 2000};
        Core::ByteWriter writer;
        writer << mail;
        EXPECT_EQ(std::vector<byte>(writer.Data().begin(), writer.Data().end()), Expected([&](Core::BinaryWriter& old) {
            old.Write(mail.mailId);
            old.WriteString(mail.title);
            old.WriteString(mail.body);
            old.Write(mail.sendUt);
            old.Write(mail.endUt);
        }));

        Core::ByteWriter currencyWriter;
        currencyWriter << CurrencyInfo{ECurrencyType::Gold, 500};
        EXPECT_EQ(currencyWriter.Size(), 1u + 8u) << "메모리의 빈틈(7바이트)은 싣지 않는다";
    }

    TEST(PacketFormatTest, MalformedPayloadsAreRejected)
    {
        C2ZAttack attack;
        const std::array<byte, 3> tooShort{};
        EXPECT_FALSE(FromBytes(attack, tooShort));

        // 개수가 실제 원소보다 크면 실패한다(거짓 개수로 큰 할당을 일으키지 않는다).
        Z2CUnitDisappear disappear;
        const auto lying = Expected([](Core::BinaryWriter& writer) {
            writer.Write(uint16_t{500});
            writer.Write(UnitId{1});
        });
        EXPECT_FALSE(FromBytes(disappear, lying));
        EXPECT_TRUE(disappear.unitIds.empty());

        // 문자열은 형식만 본다: 잘못된 UTF-8 도 읽히고, 거르는 것은 핸들러다(HandleChat, PlayerMail).
        Z2CChatNotify chat;
        const auto badUtf8 = Expected([](Core::BinaryWriter& writer) {
            writer.Write(uint32_t{1});
            writer.Write(uint16_t{2});
            writer.Write(uint8_t{0xC3});
            writer.Write(uint8_t{0x28});
        });
        ASSERT_TRUE(FromBytes(chat, badUtf8));
        EXPECT_EQ(chat.message, std::string({static_cast<char>(0xC3), static_cast<char>(0x28)}));
    }
}
