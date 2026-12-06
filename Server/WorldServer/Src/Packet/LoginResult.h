#pragma once

#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/Session.h"

// 로그인 결과(W2CLogin)를 그 클라이언트에게 되돌린다.
//
// **보내는 곳이 둘이라 함수로 뺐다** -- 실패는 LoginProcessor가, 성공은 BasicProcessor가
// 보낸다(캐시를 채우고 존에 입장시키는 일이 등록부 주인의 몫이라 갈렸다). 같은 봉투를
// 두 군데서 따로 조립하면 한쪽만 고쳐질 자리다.
//
// 게이트웨이 링크로 나가므로 W2GRelay 봉투에 싸서 clientSessionId를 함께 싣는다 --
// Gateway는 그 값만 보고 어느 소켓으로 내보낼지 정한다.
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
