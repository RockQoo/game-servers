#pragma once

// Zone <-> 클라이언트 패킷(C2Z 요청, Z2C 통지)과 그 안의 구조체(Position·UnitMove·UnitAppearInfo)는 Shared/Schema/client-zone.yml 이 원본이고
// Gen/ClientZone.h 로 생성된다(클라이언트 C# Gen/ClientZone.cs 도 같은 원본, 두 언어 바이트는 생성 바이트 테스트가 맞춘다).
// 패킷을 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. 이 파일은 패킷 도우미(사람 코드)만 둔다.
// 모두 필드를 SERIALIZE_FIELDS 에 적은 순서대로 싣는다(빈틈 없이 필드 크기만큼, Core/Src/Packet/ByteTraits.h). 만들 때는 지정 초기화로 쓴다.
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
    // 스냅샷의 우편을 한 프레임에 들어가게 자른다(뒤쪽 = 오래된 것부터 버림). totalMails 는 여기서 자르기 전 개수로 채운다.
    // 예산 = 본문 상한(kMaxFrameBodyBytes, 설정은 이보다 작을 수 없다) - 릴레이 봉투(Zone -> World -> Gateway 홉마다 하나씩 다시 씌우므로 한 겹만 뺀다).
    inline void FitSnapshotMails(Z2CPlayerSnapshot& snapshot)
    {
        snapshot.totalMails = static_cast<uint16_t>(std::min<size_t>(snapshot.mails.size(), UINT16_MAX));

        const size_t budget = kMaxFrameBodyBytes - kRelayEnvelopeBytes;
        Core::ByteWriter fixed;
        fixed << snapshot.level << snapshot.currencies << snapshot.items << snapshot.totalMails << uint16_t{};   // 마지막은 우편 개수 자리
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
