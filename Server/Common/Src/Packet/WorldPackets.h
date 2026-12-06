#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

namespace Common
{
    // 플레이어 한 명을 이 존에 들여보내는 요청. 신규 입장과 핸드오프가 **같은 패킷**이다.
    // 머리(어디로, 어느 좌표에) 뒤에 **World 가 캐시하고 있는 그 플레이어의 콘텐츠**가 실린다.
    // 존은 이걸 받아 Mail/Currency 모델을 채운 상태로 Player 를 만든다.
    //
    // **콘텐츠가 늘 때마다 여기에 한 줄이 는다.** 우편·재화 다음에 아이템이 붙으면
    // `std::vector<Item::Info> items;`가 그 자리다(SERIALIZE_FIELDS 에도 한 단어). 그 값은 **그 콘텐츠의
    // 모델 생성자로만** 들어간다 -- 모델을 빈 채로 만들어 두고 나중에 채우면 "아직 안 채워진 모델"을
    // 누가 읽는 틈이 생긴다.
    //
    // **본문이 프레임 상한(8KB)을 넘지 않게 하는 것은 보내는 쪽(World) 몫이다** -- 우편 몇 통만으로도
    // 넘을 수 있어서 World 가 최신 우편부터 예산 안까지만 싣는다(BasicProcessor::SendEnterZone).
    // 패킷은 읽고 쓰기만 한다.
    //
    // **왜 존이 DB 를 직접 안 읽고 World 가 실어 보내는가**: DB 로 나가는 관문을 World 하나로
    // 유지하기 위해서다. 존이 직접 읽기 시작하면 커넥션 관리가 두 프로세스로 갈리고, 나중에
    // 존이 올린 UnitOfWork 를 World 캐시와 대조해 위조를 거르는 자리가 사라진다.
    //
    // **이동 요청 전의 변경은 캐시에 들어 있다** -- 존이 올린 UnitOfWork 를 World 가 BASIC
    // 레인에서 계속 반영한다(BasicProcessor::HandleUnitOfWorkStream). 스트림과 핸드오프 요청이
    // 같은 TCP 링크로 오고 같은 주인(playerId)의 같은 레인에서 처리되므로, 요청 직전에 만든
    // 우편도 이미 캐시에 있다. 요청 **뒤에** 떠난 존이 만든 변경은 담기지 않는다(알려진 경합,
    // BasicProcessor::HandleZoneTransfer 주석).
    //
    // 존이 다르면 World 가 떠난 존의 링크에 W2ZLeaveZone 도 보낸다 -- 안 보내면 그쪽에 Player 와
    // 우편함이 유령으로 남는다. 예외는 이동이 취소되어 원래 존으로 되돌아올 때뿐이고, 그때는
    // 살아 있는 Player 가 권위라 이 본문의 콘텐츠를 쓰지 않는다(ZoneProcessor::HandleEnterZone).
    struct W2ZEnterZone
    {
        static constexpr PacketId kPacketId = PacketId::W2ZEnterZone;

        W2ZEnterZoneHead head;

        // 그 사람의 직업(DB players.class_id). 존이 classes.csv 의 그 줄로 최대 HP·기본 공격을 정하고, 출현 통지의
        // variant 로 둘레에 알린다(ZoneProcessor::HandleEnterZone). 어디로 갈지가 아니라 그 사람의 성질이라 head 밖에 둔다.
        ECharacterClass characterClass{};
        // 레벨·경험치(DB players.level·exp, World LevelCache). 존이 levels.csv 의 그 줄로 최대 HP·피해 백분율을 정한다.
        LevelInfo level;
        std::vector<MailInfo> mails;
        std::vector<CurrencyInfo> currencies;
        std::vector<ItemInfo> items;

        SERIALIZE_FIELDS(head, characterClass, level, mails, currencies, items)
    };
}
