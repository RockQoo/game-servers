#pragma once

#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"

// 보내는 곳이 둘이라(실패 LoginProcessor, 성공 BasicProcessor) 봉투 조립을 한 곳에 둔다.
inline void SendLoginResult(const Core::Session::SPtr& gatewaySession,
                            const Core::SessionId clientSessionId, const Common::EErrorCode errorCode,
                            const Core::RUID playerId, const std::string_view playerName,
                            const Common::ECharacterClass characterClass = Common::ECharacterClass::None,
                            const Common::LevelInfo level = Common::kStartLevel)
{
    if (!gatewaySession)
    {
        return;
    }

    Common::SendRelay(gatewaySession, PacketId::W2GRelay, clientSessionId, Common::W2CLogin{
        .errorCode = errorCode,
        .playerId = playerId,
        .playerName = std::string(playerName),
        .characterClass = characterClass,
        .level = level,
    });
}
