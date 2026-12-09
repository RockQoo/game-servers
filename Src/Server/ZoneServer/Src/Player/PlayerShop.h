#pragma once

#include "Player/PlayerContext.h"

#include "Server/Common/Src/Packet/ClientPackets.h"

// 상점 NPC 에게 사고팔기(Docs/npc-shop.html). 모델이 없다: 골드는 지갑, 아이템은 가방에 넣고 빼며 되돌리기·스냅샷은 PlayerCurrency·PlayerBag 몫이다.
// 요청마다 작업 단위 하나라 골드와 아이템이 함께 반영되거나 함께 되돌아간다. 결과 패킷은 Z2CTaskResult 뒤에 간다(ZoneUnitOfWork::OnFinished).
class PlayerShop final
{
public:
    PlayerShop() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

private:
    static void HandleBuy(const PlayerContext& context, const Common::C2ZNpcShopBuy& packet);
    static void HandleSell(const PlayerContext& context, const Common::C2ZNpcShopSell& packet);
};
