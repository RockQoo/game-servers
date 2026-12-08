#pragma once

#include "Player/PlayerContext.h"
#include "Server/Core/Src/Sync/RwLocked.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// 모델이 없다: 넣기는 지갑·가방에 하고 되돌리기·스냅샷은 PlayerCurrency·PlayerBag 몫이다.
// 처치 즉시 지급(Docs/farming.html)도 줍기와 같은 TakeLoot 길이다. 다르게 거리를 보지 않고(멀리서 죽였을 수 있다) 요청 번호는 0 이다.
class LootComponent;
class ZoneUnitOfWork;

class PlayerLoot final
{
public:
    PlayerLoot() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

    // 전제: 그 사람 BASIC 레인(지갑·가방은 BASIC 전용). 넣지 못한 룻은 오류로 되돌리지 않고 바닥에 남아 누구든 주울 수 있다.
    static void GrantKillLoot(Player& player, Zone& zone, std::span<const Common::UnitId> loots);

private:
    static void HandlePickup(const PlayerContext& context, const Common::C2ZPickup& packet);

    [[nodiscard]] static EErrorCode TakeLoot(Player& player, Zone& zone, const Common::UnitId lootId,
                                            Core::RwLocked<LootComponent>& lootSlot, ZoneUnitOfWork& unitOfWork);
};
