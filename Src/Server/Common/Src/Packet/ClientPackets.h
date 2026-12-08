#pragma once

// 원본은 Shared/Schema/client-zone.yml(Gen/ClientZone.h). include 자리를 지키려고 남긴 파일이다.
// 해석은 디스패치 앞에서 형식만 본다. 값의 타당성(길이·UTF-8·음수 가격 등)은 핸들러가 EErrorCode 로 돌려준다
// -- "형식이 틀렸다"와 "내용이 틀렸다"를 섞지 않으려는 것이다.
#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Common/Src/Combat.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/Ids.h"
