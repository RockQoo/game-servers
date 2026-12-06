#pragma once

#include <cstdint>

// 이 저장소가 쓰는 id 종류 전부(PlayerId·MailId·ItemId·UnitId·ZoneId·ChannelId·SkillId, Core::StrongId)는 Shared/Schema/ids.yml 이 원본이고
// Gen/Ids.h 로 생성된다(패킷 yml 이 필드 타입으로 쓴다). id 를 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다.
// 이 파일은 사람 코드(값)만 둔다.
//
// **세 프로세스와 클라이언트가 공유하는 계약**이라 Src/Server/Common에 둔다(PacketId/TaskKind와 같은 근거). 밑바탕 타입이 종류마다 다르다:
//
//   int64  : RUID로 발급하는 것(전역 유일 + 시간순). DB에서 BIGINT다
//   uint32 : RUID가 아닌 것. 존 번호처럼 작은 범위를 사람이 정해 쓴다
//
// **유효하지 않은 값은 전부 0이다.** 기본 생성이 0이라 초기화를 빠뜨려도 유효한 id로
// 보이지 않고, zoneId가 예전부터 "0 = 존 없음/미배정"이던 규약과도 맞는다.
//
// RUID가 0이 될 수 없는 이유: 조립식이 `(경과ms << 22) | (노드 << 12) | 시퀀스`인데
// 노드 0은 예약값이라 `Ruid::Init`이 거부한다. 그래서 발급된 값은 항상 4096 이상이다.
#include "Server/Common/Gen/Ids.h"

namespace Common
{
    inline constexpr ChannelId kFirstChannel{1};
}
