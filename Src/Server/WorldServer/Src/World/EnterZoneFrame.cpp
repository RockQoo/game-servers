#include "pch.h"
#include "World/EnterZoneFrame.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Gen/Limit.h"

namespace
{
    // 드문 경로라 실제로 한 번 써 보는 값이 가장 정확하다.
    template <typename... TValues>
    [[nodiscard]] size_t SerializedBytes(const TValues&... values)
    {
        Core::ByteWriter writer;
        (writer << ... << values);
        return writer.Size();
    }

    // 필드를 나열하지 않고 우편만 뺀 패킷을 실제로 쓴다: 필드가 늘어도 빠뜨릴 수 없다(재현: MailsOneByteOverTheBudgetAreCut).
    [[nodiscard]] size_t BytesWithoutMails(Common::W2ZEnterZone& packet)
    {
        std::vector<Common::MailInfo> mails = std::move(packet.mails);
        packet.mails.clear();
        const size_t bytes = SerializedBytes(packet);
        packet.mails = std::move(mails);
        return bytes;
    }
}

void FitMailsInFrame(Common::W2ZEnterZone& packet, const Core::SessionId clientSessionId)
{
    // 우편 말고는 크기 상한이 있어 먼저 자리를 잡고 남는 예산을 우편에 준다. 사람 단위 봉투(18)도 같은 프레임에 실린다.
    const size_t fixedBytes = BytesWithoutMails(packet) + Common::kPlayerStreamEnvelopeBytes;
    // 설정값이 아니라 상수를 쓴다: 설정은 이보다 작을 수 없어 상수 안에 들면 받는 Zone 이 어떤 설정이든 끊지 않는다.
    const size_t maxBodyBytes = Common::kMaxFrameBodyBytes;
    const size_t mailBudget = fixedBytes < maxBodyBytes ? maxBodyBytes - fixedBytes : 0;

    std::ranges::sort(packet.mails, std::ranges::greater{}, &Common::MailInfo::mailId);

    size_t usedBytes = 0;
    size_t keep = 0;
    for (const auto& mail : packet.mails)
    {
        const size_t mailBytes = SerializedBytes(mail);
        if (usedBytes + mailBytes > mailBudget)
        {
            break;
        }
        usedBytes += mailBytes;
        ++keep;
    }

    if (keep < packet.mails.size())
    {
        LOG.Warning(ELogCategory::Zone, "입장 본문이 상한을 넘어 오래된 우편을 잘라낸다")
            .KV("ClientSessionId", clientSessionId)
            .KV("Total", packet.mails.size()).KV("Sent", keep);
        packet.mails.resize(keep);
    }
}
