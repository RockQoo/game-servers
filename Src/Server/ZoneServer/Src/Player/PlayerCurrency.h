#pragma once

#include "Player/PlayerContents.h"

// 받는 패킷이 없다: 지갑을 바꾸는 요청은 다른 콘텐츠(PlayerLoot·PlayerMail)가 받아 그 작업 단위 안에서 바꾼다.
class PlayerCurrency final
{
public:
    PlayerCurrency() = delete;

    static void Init(Player& player, Common::W2ZEnterZone& packet);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
