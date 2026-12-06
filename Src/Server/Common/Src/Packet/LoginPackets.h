#pragma once

// 로그인 요청·결과(C2WLogin·W2CLogin)는 Shared/Schema/client-world.yml(Gen/ClientWorld.h, 클라이언트 C# 도 같은 원본), 클라이언트 접속·끊김 알림
// (G2WClientConnected·G2WClientDisconnected, Gateway -> World)은 Shared/Schema/gateway-world.yml(Gen/GatewayWorld.h)이 원본이다.
// 패킷을 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. include 자리를 그대로 두려고 이 파일을 남긴다.
#include "Server/Common/Src/CharacterClass.h"
#include "Server/Common/Src/ContentLimit.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/LevelInfo.h"
#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Gen/ClientWorld.h"
#include "Server/Common/Gen/GatewayWorld.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
