#pragma once

#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Network/SessionId.h"

// mail.max_count 만으로는 1MB 를 보장하지 못한다(한 통 최대 1180 바이트, 888통을 넘으면 넘친다). 넘긴 채 보내면 받는 쪽이
// 링크를 끊고, 재연결이 없어 그 프로세스의 존 전체가 빠진다.
// 최신(mailId 내림차순, RUID 는 시간순)부터 남긴다. 잘린 우편도 DB·World 캐시에는 남는다(페이징은 범위 밖, 로그만).
void FitMailsInFrame(Common::W2ZEnterZone& packet, Core::SessionId clientSessionId);
