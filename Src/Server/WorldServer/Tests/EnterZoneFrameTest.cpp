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

    TEST(EnterZoneFrameTest, SmallMailBoxIsKeptWhole)
    {
        Common::W2ZEnterZone packet{};
        packet.mails = {Mail(1, 100), Mail(2, 100)};
        FitMailsInFrame(packet, Core::SessionId{1});
        EXPECT_EQ(packet.mails.size(), 2u);
    }
}
