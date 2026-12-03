#include <gtest/gtest.h>

#include "World/EnterZoneFrame.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

// 입장 본문 자르기. 사람 단위 봉투에 싸인 뒤의 프레임 본문이 상한을 넘지 않아야 한다(넘으면 받는 존이 링크를 끊는다).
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

    // 봉투를 빼고 계산하면, 본문만 상한에 꼭 맞게 채운 우편이 봉투를 씌운 뒤 상한을 넘는다(리뷰 R01).
    TEST(EnterZoneFrameTest, MailsThatFillTheBodyExactlyStillFitWithTheEnvelope)
    {
        const size_t maxBody = Core::PacketHeader::MaxBodySize();
        const size_t emptyBytes = Common::ToBytes(Common::W2ZEnterZone{}).size();
        Core::ByteWriter writer;
        writer << Mail(1, 0);
        const size_t mailOverhead = writer.Size();

        // 봉투 없이 본문만 상한에 딱 맞게 우편을 채운다(본문 1024 바이트씩, 마지막 한 통으로 맞춘다).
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

    // 넉넉하면 하나도 자르지 않는다.
    TEST(EnterZoneFrameTest, SmallMailBoxIsKeptWhole)
    {
        Common::W2ZEnterZone packet{};
        packet.mails = {Mail(1, 100), Mail(2, 100)};
        FitMailsInFrame(packet, Core::SessionId{1});
        EXPECT_EQ(packet.mails.size(), 2u);
    }
}
