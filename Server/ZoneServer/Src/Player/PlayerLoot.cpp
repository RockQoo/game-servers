#include "pch.h"
#include "Player/PlayerLoot.h"

#include "Loot/LootComponent.h"
#include "Player/Player.h"
#include "Task/ZoneUnitOfWork.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Combat.h"

void PlayerLoot::Register(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&PlayerLoot::HandlePickup);
}

void PlayerLoot::HandlePickup(const PlayerContext& context, const Common::C2ZPickup& packet)
{
    auto& player = context.player;
    ZoneUnitOfWork unitOfWork(packet, &player);

    if (unitOfWork.IsFrozen())
    {
        // 존을 옮기는 중이다. 룻은 이 존에 남으므로 되돌려 보내지 않고 거절한다(옮긴 존에는 그 룻이 없다).
        unitOfWork.SetError(EErrorCode::ZoneTransferInProgress);
        return;
    }

    // 죽은 사람은 부활할 때까지 줍지 못한다(이동·공격과 같다). 클라이언트도 막지만 서버가 권위다.
    if (player.IsDead())
    {
        unitOfWork.SetError(EErrorCode::LootPickerDead);
        return;
    }

    const auto unit = context.zone.Units().FindUnit(packet.loot);
    auto* const lootSlot = unit ? unit->Find<LootComponent>() : nullptr;
    if (lootSlot == nullptr)
    {
        unitOfWork.SetError(EErrorCode::LootNotFound);
        return;
    }

    const auto lootPosition = unit->GetPosition();
    const auto playerPosition = player.GetPosition();
    const float dx = lootPosition.x - playerPosition.x;
    const float dy = lootPosition.y - playerPosition.y;
    if (dx * dx + dy * dy > Common::kPickupRange * Common::kPickupRange)
    {
        unitOfWork.SetError(EErrorCode::LootTooFar);
        return;
    }

    // **룻 칸의 쓰기 잠금을 쥔 채 준다.** 다른 사람의 줍기와 시간 초과(LootSpawner)도 이 잠금 안에서 표시를 보므로
    // 먼저 표시한 한 명만 이긴다. 주는 것이 실패하면(가방이 참) 표시하지 않아 룻이 남는다.
    auto loot = lootSlot->WLock();
    if (loot->IsTaken())
    {
        unitOfWork.SetError(EErrorCode::LootAlreadyTaken);
        return;
    }

    const auto errorCode = loot->IsGold()
        ? player.GetWallet().AddCurrency(ECurrencyType::Gold, loot->GetAmount(), unitOfWork)
        : player.GetBag().WLock()->AddItem(loot->GetItemType(), loot->GetAmount(), unitOfWork);
    if (errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }

    loot->MarkTaken();
    (void)context.zone.Units().RemoveUnit(packet.loot);
}
