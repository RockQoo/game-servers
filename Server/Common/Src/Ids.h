#pragma once

#include <cstdint>

#include "Server/Core/Src/Base/StrongId.h"

namespace Common
{
    // 이 저장소가 쓰는 id 종류 전부. **세 프로세스와 클라이언트가 공유하는 계약**이라
    // Server/Common에 둔다(PacketId/TaskKind와 같은 근거).
    //
    // 밑바탕 타입이 종류마다 다른 것에 주의:
    //
    //   int64  : RUID로 발급하는 것(전역 유일 + 시간순). DB에서 BIGINT다
    //   uint32 : RUID가 아닌 것. 존 번호처럼 작은 범위를 사람이 정해 쓴다
    //
    // **유효하지 않은 값은 전부 0이다.** 기본 생성이 0이라 초기화를 빠뜨려도 유효한 id로
    // 보이지 않고, zoneId가 예전부터 "0 = 존 없음/미배정"이던 규약과도 맞는다.
    //
    // RUID가 0이 될 수 없는 이유: 조립식이 `(경과ms << 22) | (노드 << 12) | 시퀀스`인데
    // 노드 0은 예약값이라 `Ruid::Init`이 거부한다. 그래서 발급된 값은 항상 4096 이상이다.

    // 플레이어 계정. DB players.player_id
    using PlayerId = Core::StrongId<struct PlayerIdTag, int64_t>;

    // 우편 한 통. DB mails.mail_id (단독 PK)
    using MailId = Core::StrongId<struct MailIdTag, int64_t>;

    // 가방의 아이템 묶음(스택) 하나. DB items.item_id (단독 PK). **묶음이 처음 생길 때만** 발급하고,
    // 같은 종류를 더 주우면 그 묶음의 개수만 는다.
    using ItemId = Core::StrongId<struct ItemIdTag, int64_t>;

    // 존 안에서 움직이고 틱을 받는 것 하나. 플레이어는 자기 PlayerId 와 **같은 값**을 쓰고,
    // 나중에 몬스터가 붙으면 같은 공간에서 따로 발급한다 -- 한 컨테이너에 같이 들어가므로
    // 값이 겹치면 안 된다.
    using UnitId = Core::StrongId<struct UnitIdTag, int64_t>;

    // 존 번호. 1부터 시작하고 0은 "존 없음/미배정" 예약값이다.
    // **RUID가 아니다** -- 2x2 격자의 고정 번호라 사람이 정한다(ParseZoneList).
    using ZoneId = Core::StrongId<struct ZoneIdTag, uint32_t>;

    // 채널 번호. **같은 존 배치를 여러 벌 띄운 것 중 몇 번째인가**이고, 1부터 시작한다(0 = 미배정).
    // 특정 존에 사람이 몰릴 때 부하를 나누려고 있다 -- Zone 프로세스 하나가 채널 하나를 맡고(--channel=N),
    // World 가 입장·존 이동 때 인원을 보고 채널을 고른다. **클라이언트는 채널을 모른다.**
    using ChannelId = Core::StrongId<struct ChannelIdTag, uint16_t>;

    inline constexpr ChannelId kFirstChannel{1};

    // 기술 번호. Data/skills.csv 의 id 열(1~254)이고 공격 요청(C2ZAttack)·결과 통지에 1바이트로 실린다. 서버·클라이언트·봇이
    // 같은 csv 를 읽는다. 255 는 몬스터 기본 공격 예약값이다(Common::kMonsterAttackSkill, 수치는 monsters.csv 줄).
    using SkillId = Core::StrongId<struct SkillIdTag, uint8_t>;
}
