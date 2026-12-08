#pragma once

// 패킷 원본은 Shared/Schema/client-zone.yml(Gen/ClientZone.h). 이 파일은 도우미만 둔다.
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Gen/Limit.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/MailInfo.h"

#include "Server/Common/Gen/ClientZone.h"

namespace Common
{
    // 뒤쪽(오래된 것)부터 버린다. totalMails 는 자르기 전 개수.
    // 릴레이 봉투는 홉마다 하나씩 다시 씌우므로 한 겹만 뺀다.
    inline void FitSnapshotMails(Z2CPlayerSnapshot& snapshot)
    {
        snapshot.totalMails = static_cast<uint16_t>(std::min<size_t>(snapshot.mails.size(), UINT16_MAX));

        const size_t budget = kMaxFrameBodyBytes - kRelayEnvelopeBytes;
        // 필드를 나열하지 않고 우편만 뺀 패킷을 실제로 쓴다: 필드가 늘어도 빠뜨릴 수 없다.
        std::vector<MailInfo> mails = std::move(snapshot.mails);
        snapshot.mails.clear();
        Core::ByteWriter fixed;
        fixed << snapshot;
        snapshot.mails = std::move(mails);
        size_t used = fixed.Size();

        size_t keep = 0;
        for (const auto& mail : snapshot.mails)
        {
            Core::ByteWriter one;
            one << mail;
            if (used + one.Size() > budget)
            {
                break;
            }
            used += one.Size();
            ++keep;
        }
        snapshot.mails.resize(keep);
    }
}
