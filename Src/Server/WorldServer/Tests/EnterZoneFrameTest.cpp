#include <gtest/gtest.h>

#include "World/EnterZoneFrame.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Gen/Limit.h"

// 봉투에 싸인 뒤의 프레임 본문이 상한을 넘으면 받는 존이 링크를 끊는다.
namespace
{
    [[nodiscard]] Common::MailInfo Mail(const int64_t id, const size_t bodyBytes)
    {
        return Common::MailInfo{.mailId = Common::MailId{id}, .title = {}, .body = std::string(bodyBytes, 'a'),
                                .sendUt = 0, .endUt = 0};
    }

    [[nodiscard]] size_t FrameBodyBytes(const Common::W2ZEnterZone& packet)
    {
        return Common::WrapPlayerStream(1, 1, static_cast<uint16_t>(Common::W2ZEnterZone::kPacketId),
                                        Common::ToBytes(packet)).size();
    }

    // 막는 것: 봉투를 빼고 계산하면 본문만 상한에 꼭 맞게 채운 우편이 봉투를 씌운 뒤 상한을 넘는다.
    TEST(EnterZoneFrameTest, MailsThatFillTheBodyExactlyStillFitWithTheEnvelope)
    {
        const size_t maxBody = Common::kMaxFrameBodyBytes;
        const size_t emptyBytes = Common::ToBytes(Common::W2ZEnterZone{}).size();
        Core::ByteWriter writer;
        writer << Mail(1, 0);
        const size_t mailOverhead = writer.Size();

        Common::W2ZEnterZone packet{};
        size_t remaining = maxBody - emptyBytes;
        int64_t id = 1000;
        while (remaining > 0)
        {
            const size_t bodyBytes = std::min<size_t>(1024, remaining - mailOverhead);
            packet.mails.push_back(Mail(id--, bodyBytes));
            remaining -= mailOverhead + bodyBytes;
            ASSERT_TRUE(remaining == 0 || remaining > mailOverhead);
        }
        ASSERT_EQ(Common::ToBytes(packet).size(), maxBody);

        FitMailsInFrame(packet, Core::SessionId{1});
        EXPECT_LE(FrameBodyBytes(packet), maxBody) << "봉투까지 씌운 본문이 상한 안이어야 한다";
        EXPECT_FALSE(packet.mails.empty());
    }

    // 우편 합이 totalBytes 가 되게 채운다(마지막 한 통의 본문 길이로 맞춘다).
    void FillMails(Common::W2ZEnterZone& packet, size_t totalBytes)
    {
        Core::ByteWriter writer;
        writer << Mail(1, 0);
        const size_t mailOverhead = writer.Size();
        int64_t id = 100000;
        while (totalBytes > 0)
        {
            const size_t bodyBytes = totalBytes >= 2 * (mailOverhead + 1024) ? 1024 : totalBytes - mailOverhead;
            packet.mails.push_back(Mail(id--, bodyBytes));
            totalBytes -= mailOverhead + bodyBytes;
        }
    }

    [[nodiscard]] Common::W2ZEnterZone PacketWithEveryFixedField()
    {
        return Common::W2ZEnterZone{
            .head = {.zoneId = Common::ZoneId{1}, .x = 1.0f, .y = 2.0f},
            .gatewayLinkId = 7,
            .currencies = {Common::CurrencyInfo{.type = Common::ECurrencyType::Gold, .amount = 1}},
        };
    }

    [[nodiscard]] size_t MailBudget(Common::W2ZEnterZone packet)
    {
        packet.mails.clear();
        return Common::kMaxFrameBodyBytes - FrameBodyBytes(packet);
    }

    // 막는 것: 고정 바이트를 필드 나열로 세다 새 필드(gatewayLinkId)를 빠뜨리면 예산이 그만큼 커져 상한을 넘긴다.
    TEST(EnterZoneFrameTest, MailsOneByteOverTheBudgetAreCut)
    {
        Common::W2ZEnterZone packet = PacketWithEveryFixedField();
        FillMails(packet, MailBudget(packet) + 1);
        const size_t total = packet.mails.size();

        FitMailsInFrame(packet, Core::SessionId{1});
        EXPECT_LE(FrameBodyBytes(packet), Common::kMaxFrameBodyBytes);
        EXPECT_EQ(packet.mails.size(), total - 1);
    }

    TEST(EnterZoneFrameTest, MailsThatFillTheBudgetExactlyAreAllKept)
    {
        Common::W2ZEnterZone packet = PacketWithEveryFixedField();
        FillMails(packet, MailBudget(packet));
        const size_t total = packet.mails.size();

        FitMailsInFrame(packet, Core::SessionId{1});
        EXPECT_EQ(packet.mails.size(), total);
        EXPECT_EQ(FrameBodyBytes(packet), Common::kMaxFrameBodyBytes);
    }

    TEST(EnterZoneFrameTest, SmallMailBoxIsKeptWhole)
    {
        Common::W2ZEnterZone packet{};
        packet.mails = {Mail(1, 100), Mail(2, 100)};
        FitMailsInFrame(packet, Core::SessionId{1});
        EXPECT_EQ(packet.mails.size(), 2u);
    }
}
