#pragma once

#include "Player/PlayerContents.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// 상태를 두지 않는다(전부 static): 두면 여러 레인 스레드가 공유하는 멤버가 된다.
// 핸들러는 롤백을 부르지 않는다: 실패하면 작업 단위가 태스크를 역순으로 Rollback 에 넘긴다(핸들러마다 적으면 추가와 되돌리기가 갈린다).
class PlayerMail final
{
public:
    PlayerMail() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

    static void Init(Player& player, Common::W2ZEnterZone& packet);

    [[nodiscard]] static bool HasTickWork(const Player& player, const UnitTickContext& context);

    static void Tick(Player& player, const UnitTickContext& context, ZoneUnitOfWork& unitOfWork);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);

private:
    static void HandleMailAdd(const PlayerContext& context, Common::C2ZMailAdd&& packet);
    static void HandleMailDel(const PlayerContext& context, const Common::C2ZMailDel& packet);

    static void HandleMailBuy(const PlayerContext& context, Common::C2ZMailBuy&& packet);
};
