#pragma once

#include "Player/PlayerContents.h"

// 받는 패킷이 아직 없다: 넣는 길은 PlayerLoot 뿐이다. 가방을 쓰는 요청(버리기 등)이 붙으면 그 Register·핸들러는 여기에 둔다.
class PlayerBag final
{
public:
    PlayerBag() = delete;

    static void Init(Player& player, Common::W2ZEnterZone& packet);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
