#pragma once

#include "Player/PlayerContext.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// **전투 콘텐츠의 요청 처리기.** 우편(PlayerMail)과 같은 모양이다 -- 콘텐츠 하나 = 파일 하나.
//
// 판정 자체는 존이 한다(Zone::ResolveAttack) -- 몬스터의 공격도 같은 판정을 지나야 규칙이 한 곳에 남는다.
// 여기는 "플레이어의 요청"을 그 판정으로 옮기고, 거절이면 그 사람에게만 이유를 돌려준다.
//
// DB 에 남는 것이 없어 UnitOfWork 를 열지 않는다. HP 는 존을 옮기면 다시 가득 찬다(World 에 올리지 않는다).
class PlayerCombat final
{
public:
    PlayerCombat() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

private:
    static void HandleAttack(const PlayerContext& context, const Common::C2ZAttack& packet);
};
