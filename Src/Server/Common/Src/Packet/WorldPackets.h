#pragma once

// 플레이어 한 명을 존에 들여보내는 요청(W2ZEnterZone)은 World <-> Zone 링크 패킷이라 Shared/Schema/world-zone.yml 이 원본이고
// Gen/WorldZone.h 로 생성된다(ZoneLinkPackets.h 가 include). 패킷을 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다.
// include 자리를 그대로 두려고 이 파일을 남긴다.
#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/ItemInfo.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
