#pragma once

// 클라이언트가 보내는 요청(C2Z*) 하나 = 구조체 하나, 이름은 패킷 id 그대로. Shared/Schema/client-zone.yml 이 원본이고 Z2C 통지와 같이
// Gen/ClientZone.h 로 생성된다(클라이언트 C# 도 같은 원본). 패킷을 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다.
// include 자리를 그대로 두려고 이 파일을 남긴다.
//
// **파싱이 핸들러 안에 있지 않은 이유**: 예전에는 핸들러마다 바이트 리더를 열고 ReadString/Read를 늘어놓은 뒤 실패하면
// InvalidPayload를 UnitOfWork에 넣었다. 그러면 콘텐츠 코드 절반이 바이트 해석이고, "형식이 틀렸다"와 "내용이 틀렸다"(잔액 부족 등)가
// 같은 자리에서 섞인다. 파싱을 디스패치 앞으로 빼면 핸들러는 이미 해석된 값만 받는다
// -- Player/PlayerContext.h 와 Src/Server/Core/Src/Packet/PacketDispatcher.h 참고.
//
// 해석은 **형식만** 본다(바이트를 읽을 수 있는가). 값의 타당성(문자열 길이·UTF-8, 음수 가격, 말이 안 되는
// 만료 시간 등)은 콘텐츠 판단이라 핸들러가 EErrorCode로 돌려준다.
#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Ids.h"
