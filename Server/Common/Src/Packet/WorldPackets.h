#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Packet/BinaryReader.h"
#include "Server/Core/Src/Packet/BinaryWriter.h"
#include "Server/Core/Src/Packet/PacketHeader.h"

namespace Common
{
    // World가 존에게 보내는 요청 중 **가변 길이 본문**을 가진 것. 고정 레이아웃만 있는 것은
    // World쪽 ZoneLinkPackets.h의 구조체를 그대로 memcpy하면 되므로 여기 둘 필요가 없다.
    //
    // C2Z 요청(Packet/ClientPackets.h)과 같은 규약이다: **파싱은 디스패치 앞에서 끝나고**,
    // 핸들러는 이미 해석된 구조체를 받는다.

    // 플레이어 한 명을 이 존에 들여보내는 요청. 신규 입장과 핸드오프가 **같은 패킷**이다
    // (World의 두 경로가 아래 Serialize 하나로 같은 바이트를 만든다).
    //
    // **콘텐츠가 늘 때마다 여기에 한 줄이 는다.** 우편·재화 다음에 아이템이 붙으면
    // `std::vector<Item::Info> items;`가 그 자리다. 고쳐야 할 곳은 셋뿐이다:
    //   ① 이 구조체의 필드   ② Parse의 해당 블록   ③ Player(ZoneServer) 생성자의 인자
    // 그리고 그 값은 **그 콘텐츠의 모델 생성자로만** 들어간다 -- 모델을 빈 채로 만들어 두고
    // 나중에 채우면 "아직 안 채워진 모델"을 누가 읽는 틈이 생긴다.
    //
    // **쓰는 쪽과 읽는 쪽이 한 구조체 안에 있다**(Serialize/Parse). 예전에는 쓰는 쪽이
    // World 프로젝트의 별도 헤더에 있어서, 필드를 하나 늘릴 때 두 파일을 같이 고쳐야 했고
    // 한쪽만 고치면 와이어에서 조용히 어긋났다. 바이트 포맷의 표는 Packet/ZoneLinkPackets.h다.
    struct W2ZEnterZone
    {
        static constexpr PacketId kPacketId = PacketId::W2ZEnterZone;
        W2ZEnterZoneHead head{};

        std::vector<MailInfo> mails;
        std::vector<CurrencyInfo> currencies;

        [[nodiscard]] bool Parse(const std::span<const byte> payload)
        {
            if (payload.size() < sizeof(W2ZEnterZoneHead))
            {
                return false;
            }
            std::memcpy(&head, payload.data(), sizeof(W2ZEnterZoneHead));

            Core::BinaryReader binaryReader(payload.subspan(sizeof(W2ZEnterZoneHead)));

            uint16_t mailCount{};
            if (!binaryReader.Read(mailCount))
            {
                return false;
            }

            mails.reserve(mailCount);
            for (uint16_t i = 0; i < mailCount; ++i)
            {
                MailInfo info{};
                if (!binaryReader.Read(info.mailId) || !binaryReader.ReadString(info.title)
                    || !binaryReader.ReadString(info.body) || !binaryReader.Read(info.sendUt)
                    || !binaryReader.Read(info.endUt))
                {
                    return false;
                }
                mails.push_back(std::move(info));
            }

            uint16_t currencyCount{};
            if (!binaryReader.Read(currencyCount))
            {
                return false;
            }

            currencies.reserve(currencyCount);
            for (uint16_t i = 0; i < currencyCount; ++i)
            {
                CurrencyInfo info{};
                if (!binaryReader.Read(info.type) || !binaryReader.Read(info.amount))
                {
                    return false;
                }
                currencies.push_back(info);
            }

            return true;
        }

        // **바이트 예산으로 우편을 잘라낸다.** 우편함 통 수 상한(kMaxMailCount)만으로는
        // 부족하다 -- 제목 128 + 본문 1024 바이트가 상한이라 **몇 통만으로도 8192 를 넘는다.**
        // 넘긴 채로 보내면 받는 쪽 Core::PacketBuffer 가 예외를 던져 **Zone<->World 링크가
        // 끊기고**, 재연결이 없어서 그 프로세스의 존 전체가 서비스에서 빠진다(재현했다).
        //
        // 자르는 순서는 **mailId 내림차순 = 최신순**이다(RUID 는 시간순으로 커진다). 오래된
        // 것이 잘리는 편이 덜 이상하고, 잘린 우편도 DB 와 World 캐시에는 그대로 남아 있다 --
        // 존이 그 화면에 못 보여줄 뿐이다. 근본 해결(페이징)은 범위 밖이라 로그만 남긴다.
        [[nodiscard]] std::vector<byte> Serialize() const
        {
            // 재화는 종류 수가 고정이라 먼저 자리를 잡아두고, 남는 예산을 우편에 준다.
            const size_t currencyBytes = sizeof(uint16_t)
                + currencies.size() * (sizeof(ECurrencyType) + sizeof(int64_t));
            const size_t fixedBytes = sizeof(W2ZEnterZoneHead) + sizeof(uint16_t) + currencyBytes;

            // 예산이 음수가 되지 않게 가드한다 -- 재화 종류가 폭발하면 우편을 0통 싣는다.
            const size_t maxBodyBytes = Core::PacketHeader::MaxBodySize();
            const size_t mailBudget = fixedBytes < maxBodyBytes ? maxBodyBytes - fixedBytes : 0;

            std::vector<const MailInfo*> sorted;
            sorted.reserve(mails.size());
            for (const auto& info : mails)
            {
                sorted.push_back(&info);
            }
            std::sort(sorted.begin(), sorted.end(),
                      [](const MailInfo* left, const MailInfo* right) { return right->mailId < left->mailId; });

            std::vector<const MailInfo*> selected;
            selected.reserve(sorted.size());
            size_t usedBytes = 0;
            for (const auto* const info : sorted)
            {
                const size_t entryBytes = sizeof(MailId::ValueType)
                    + sizeof(uint16_t) + info->title.size()
                    + sizeof(uint16_t) + info->body.size()
                    + sizeof(int64_t) + sizeof(int64_t);
                if (usedBytes + entryBytes > mailBudget)
                {
                    break;
                }
                usedBytes += entryBytes;
                selected.push_back(info);
            }

            if (selected.size() < mails.size())
            {
                LOG.Warning(ELogCategory::Zone, "EnterZone 본문이 상한을 넘어 오래된 우편을 잘라낸다")
                    .KV("ClientSessionId", head.clientSessionId)
                    .KV("Total", mails.size()).KV("Sent", selected.size());
            }

            Core::BinaryWriter binaryWriter;
            binaryWriter.Write(head);

            binaryWriter.Write(static_cast<uint16_t>(selected.size()));
            for (const auto* const info : selected)
            {
                binaryWriter.Write(info->mailId);
                binaryWriter.WriteString(info->title);
                binaryWriter.WriteString(info->body);
                binaryWriter.Write(info->sendUt);
                binaryWriter.Write(info->endUt);
            }

            binaryWriter.Write(static_cast<uint16_t>(currencies.size()));
            for (const auto& info : currencies)
            {
                binaryWriter.Write(info.type);
                binaryWriter.Write(info.amount);
            }

            return binaryWriter.MoveBuffer();
        }
    };
}
