#pragma once

#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Core/Src/Network/SessionId.h"

// **입장 본문이 프레임 상한(Common::kMaxFrameBodyBytes, 1MB)을 넘지 않게 우편을 잘라낸다.** 우편함 통 수 상한(zone.cfg mail.max_count)만으로는
// 보장하지 못한다 -- 한 통이 최대 1180 바이트라 기본 100 통(약 118KB)은 들지만, mail.max_count 를 888 넘게 올리면 1MB 를 넘는다.
// (본문 상한이 8192 이던 때는 몇 통만으로도 넘었다.) 넘긴 채로 보내면
// 받는 쪽 Core::PacketBuffer 가 예외를 던져 **Zone<->World 링크가 끊기고**, 재연결이 없어서 그 프로세스의
// 존 전체가 서비스에서 빠진다(재현했다).
//
// 자르는 순서는 **mailId 내림차순 = 최신순**이다(RUID 는 시간순으로 커진다). 오래된 것이 잘리는 편이
// 덜 이상하고, 잘린 우편도 DB 와 World 캐시에는 그대로 남아 있다 -- 존이 그 화면에 못 보여줄 뿐이다.
// 근본 해결(페이징)은 범위 밖이라 로그만 남긴다.
void FitMailsInFrame(Common::W2ZEnterZone& packet, Core::SessionId clientSessionId);
