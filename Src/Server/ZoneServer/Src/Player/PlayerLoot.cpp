#include "pch.h"
#include "Player/PlayerLoot.h"

#include "Loot/LootComponent.h"
#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/Player.h"
#include "Player/PlayerBag.h"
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
        // 우편과 달리 World 로 되돌리지 않고 거절한다: 룻은 이 존에 있어 옮긴 존에서는 못 줍는다.
        unitOfWork.SetError(EErrorCode::ZoneTransferInProgress);
        return;
    }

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

    if (const auto errorCode = TakeLoot(player, context.zone, packet.loot, *lootSlot, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
    }
}

void PlayerLoot::GrantKillLoot(Player& player, Zone& zone, const std::span<const Common::UnitId> loots)
{
    if (player.IsDead())
    {
        return;
    }

    // 룻 하나가 작업 단위 하나다: 묶으면 뒤 룻 예외가 앞 룻의 골드까지 되돌린다.
    // 재현: ZoneFlowKillLootTest.ExceptionOnALaterLootKeepsTheEarlierLootsGold
    // 한계(줍기도 같다): bad_alloc 은 못 막는다 -- 지갑·가방은 대입 뒤 기록해 AddTask 가 던지면 못 되돌리고(메모리만 늘고 룻도 남는다),
    // 커밋 뒤 TryRemoveUnit 이 던지면 표시된 룻이 바닥에 남아 아무도 못 줍다가 시간 초과로도 빠지지 않는다.
    for (const auto lootId : loots)
    {
        const auto unit = zone.Units().FindUnit(lootId);
        auto* const lootSlot = unit ? unit->Find<LootComponent>() : nullptr;
        if (lootSlot == nullptr)
        {
            continue;
        }
        ZoneUnitOfWork unitOfWork(&player);
        if (unitOfWork.IsFrozen())
        {
            return;
        }
        zone.NotifyKillLootGrantForTest(lootId);
        // 결과를 SetError 로 옮기지 않는다: 실패한 넣기는 아무것도 바꾸지 않아 작업 단위가 비고, 그 룻만 바닥에 남는다.
        (void)TakeLoot(player, zone, lootId, *lootSlot, unitOfWork);
    }
}

EErrorCode PlayerLoot::TakeLoot(Player& player, Zone& zone, const Common::UnitId lootId,
                                Core::RwLocked<LootComponent>& lootSlot, ZoneUnitOfWork& unitOfWork)
{
    // 두 객체 원자 처리라 변수 잠금: 룻 칸을 쥔 채 지갑·가방에 넣는다. 다른 줍기와 시간 초과(LootSpawner)도 이 잠금 안에서 표시를 봐
    // 한 명만 이긴다. 넣기가 실패하면(가방이 참) 표시하지 않아 룻이 남는다.
    auto loot = lootSlot.WLock();
    if (loot->IsTaken())
    {
        return EErrorCode::LootAlreadyTaken;
    }

    const auto errorCode = loot->IsGold()
        ? player.Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, loot->GetAmount(), unitOfWork)
        : PlayerBag::AddItem(player, zone, loot->GetTemplateId(), loot->GetAmount(), unitOfWork);
    if (errorCode != EErrorCode::Success)
    {
        return errorCode;
    }

    // 바닥에서 빼기는 커밋 뒤다: 판정 앞 실패(바이트 만들기 등)로 지갑·가방이 롤백되면 룻도 남아야 한다.
    // 재현: ZoneFlowKillLootTest.PickupRolledBackByTheCommitLeavesTheLootOnTheGround
    loot->MarkTaken();
    unitOfWork.OnCommitted([&zone, lootId] { (void)zone.Units().TryRemoveUnit(lootId); });
    // 칸 참조를 잡지 않고 다시 찾는다: 부르는 쪽의 유닛 포인터가 작업 단위보다 먼저 풀린다.
    unitOfWork.OnRolledBack([&zone, lootId] {
        if (const auto unit = zone.Units().FindUnit(lootId))
        {
            unit->Get<LootComponent>().WLock()->UnmarkTaken();
        }
    });
    return EErrorCode::Success;
}
