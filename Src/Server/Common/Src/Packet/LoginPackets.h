#pragma once

// 원본은 Shared/Schema/client-world.yml·gateway-world.yml(Gen/ClientWorld.h·GatewayWorld.h). include 자리를 지키려고 남긴 파일이다.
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
