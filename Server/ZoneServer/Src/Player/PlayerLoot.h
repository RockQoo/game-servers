#pragma once

#include "Player/PlayerContext.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// **룻 줍기의 요청 처리기.** 콘텐츠 하나 = 파일 하나(PlayerMail 과 같은 모양).
//
// 줍기 하나가 UnitOfWork 하나다: 골드면 지갑(CurrencyTask), 아이템이면 가방(AddItemTask 또는 ItemCountTask).
// 성공하면 그 태스크가 World(DB)와 그 클라이언트(Z2CTaskResult)로 같이 나가고, 실패하면 오류 코드만 간다.
class PlayerLoot final
{
public:
    PlayerLoot() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

private:
    static void HandlePickup(const PlayerContext& context, const Common::C2ZPickup& packet);
};
