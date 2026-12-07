#include "pch.h"
#include "World/EnterZoneFrame.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Gen/Limit.h"

namespace
{
    // 직렬화했을 때의 바이트 수. 입장 본문의 예산 계산에만 쓴다(드문 경로라 한 번 써 보는 값이 정확하다).
    template <typename... TValues>
    [[nodiscard]] size_t SerializedBytes(const TValues&... values)
    {
        Core::ByteWriter writer;
        (writer << ... << values);
        return writer.Size();
    }
}

void FitMailsInFrame(Common::W2ZEnterZone& packet, const Core::SessionId clientSessionId)
{
    // 머리·직업·레벨, 재화(종류 수 고정)와 가방(칸 수 상한, 300바이트 남짓)은 먼저 자리를 잡아두고, 남는 예산을 우편에 준다(우편 개수 uint16 포함).
    // 봉투(사람 단위, 18바이트)도 같은 프레임에 실리므로 그만큼 뺀다.
    const size_t fixedBytes = SerializedBytes(packet.head, packet.characterClass, packet.level, packet.currencies, packet.items) + sizeof(uint16_t)
        + Common::kPlayerStreamEnvelopeBytes;
    // 설정값(packet.max_body_bytes)이 아니라 상수를 쓴다 -- 설정은 이보다 작을 수 없어서, 상수 안에 들면 받는 Zone 이 어떤 설정이든 끊지 않는다.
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
