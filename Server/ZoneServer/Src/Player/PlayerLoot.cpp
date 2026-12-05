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

    if (const auto errorCode = TakeLoot(player, context.zone, packet.loot, *lootSlot, unitOfWork); errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
    }
}

void PlayerLoot::GrantKillLoot(Player& player, Zone& zone, const std::span<const Common::UnitId> loots)
{
    // 몬스터 한 마리의 룻 전부가 UnitOfWork 하나다(골드 + 아이템이 같은 World 스트림 = 같은 DB 트랜잭션). 요청 패킷이 없는 쪽 생성자 --
    // 클라이언트는 requestPacketId 0 으로 "서버가 넣어 준 것"을 안다.
    ZoneUnitOfWork unitOfWork(&player);
    if (unitOfWork.IsFrozen() || player.IsDead())
    {
        return;   // 존을 옮기는 중이거나 쓰러져 있다(줍기와 같은 규칙). 룻은 이 존 바닥에 남는다
    }

    for (const auto lootId : loots)
    {
        const auto unit = zone.Units().FindUnit(lootId);
        auto* const lootSlot = unit ? unit->Find<LootComponent>() : nullptr;
        if (lootSlot == nullptr)
        {
            continue;   // 그사이 누가 주웠거나 시간이 지났다
        }
        // 못 넣은 것(가방이 참, 이미 주워짐)은 오류로 전체를 되돌리지 않는다 -- 넣은 골드는 그대로 두고 그 룻만 바닥에 남긴다.
        // 실패한 넣기는 아무것도 바꾸지 않으므로(지갑·가방 함수 규약) 이 UoW 에 반쯤 들어간 것이 없다.
        (void)TakeLoot(player, zone, lootId, *lootSlot, unitOfWork);
    }
}

EErrorCode PlayerLoot::TakeLoot(Player& player, Zone& zone, const Common::UnitId lootId, Core::RwLocked<LootComponent>& lootSlot,
                                ZoneUnitOfWork& unitOfWork)
{
    // **룻 칸의 쓰기 잠금을 쥔 채 준다.** 다른 사람의 줍기와 시간 초과(LootSpawner)도 이 잠금 안에서 표시를 보므로
    // 먼저 표시한 한 명만 이긴다. 주는 것이 실패하면(가방이 참) 표시하지 않아 룻이 남는다.
    auto loot = lootSlot.WLock();
    if (loot->IsTaken())
    {
        return EErrorCode::LootAlreadyTaken;
    }

    const auto errorCode = loot->IsGold()
        ? player.GetWallet().AddCurrency(ECurrencyType::Gold, loot->GetAmount(), unitOfWork)
        : player.GetBag().WLock()->AddItem(loot->GetItemType(), loot->GetAmount(), unitOfWork);
    if (errorCode != EErrorCode::Success)
    {
        return errorCode;
    }

    loot->MarkTaken();
    (void)zone.Units().RemoveUnit(lootId);
    return EErrorCode::Success;
}
