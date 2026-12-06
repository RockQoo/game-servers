#include "pch.h"
#include "Player/PlayerLoot.h"

#include "Loot/LootComponent.h"
#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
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
    if (player.IsDead())
    {
        return;   // 쓰러져 있다(줍기와 같은 규칙). 룻은 이 존 바닥에 남는다
    }

    // **룻 하나가 UnitOfWork 하나다**(줍기와 같은 모양). TakeLoot 는 넣는 데 성공하면 그 자리에서 룻을 바닥에서 빼므로(MarkTaken + RemoveUnit),
    // 여러 룻을 UoW 하나로 묶으면 뒤 룻에서 예외가 날 때 UoW 는 앞 룻의 골드까지 되돌리는데 앞 룻은 이미 바닥에 없어 골드가 사라진다
    // (리뷰 R2·C1-02). 룻마다 끊으면 예외는 그 룻의 UoW 만 되돌리고(그 룻은 아직 표시 전이라 바닥에 남는다) 앞 룻은 이미 커밋됐다.
    // **메모리 부족(bad_alloc)은 이 말에서 빠진다**(줍기도 같은 기존 빈틈, 2차 리뷰 R1·C1-01, 이번엔 고치지 않음):
    //  - 지갑·가방은 값을 바꾼 뒤 태스크를 기록한다. 기록(AddTask)에서 던지면 UoW 는 그 변경을 모르므로 되돌리지 못한다 -- 메모리의 골드·아이템은
    //    늘었는데 DB 로는 가지 않고 룻도 바닥에 남는다.
    //  - RemoveUnit 이 룻을 맵에서 뺀 뒤 지울 목록(_removingUnits)에 넣다가 던지면 UoW 는 넣은 것을 되돌리는데 룻은 이미 맵에 없어 그 룻이 사라진다.
    // 요청 패킷이 없는 쪽 생성자 -- 클라이언트는 requestPacketId 0 으로 "서버가 넣어 준 것"을 안다.
    for (const auto lootId : loots)
    {
        const auto unit = zone.Units().FindUnit(lootId);
        auto* const lootSlot = unit ? unit->Find<LootComponent>() : nullptr;
        if (lootSlot == nullptr)
        {
            continue;   // 그사이 누가 주웠거나 시간이 지났다
        }
        ZoneUnitOfWork unitOfWork(&player);
        if (unitOfWork.IsFrozen())
        {
            return;   // 존을 옮기는 중이다(줍기와 같은 규칙). 남은 룻은 이 존 바닥에 남는다
        }
        zone.NotifyKillLootGrantForTest(lootId);
        // 못 넣은 것(가방이 참, 이미 주워짐)은 오류로 되돌리지 않고 그 룻만 바닥에 남긴다 -- 실패한 넣기는 아무것도 바꾸지 않으므로(지갑·가방
        // 함수 규약) 이 UoW 는 비어 있고 아무것도 보내지 않는다(줍기처럼 오류 결과를 보내지도 않는다 -- 요청한 적이 없다).
        // 예외로 빠져 되돌릴 때도 요청 번호 0 이라 오류 결과를 보내지 않는다(ZoneUnitOfWork 소멸자, 2차 리뷰 C1-02).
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
        ? player.Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, loot->GetAmount(), unitOfWork)
        : player.Get<BagModel>().AddItem(loot->GetItemType(), loot->GetAmount(), zone.GetLimits().maxItemStack, unitOfWork);
    if (errorCode != EErrorCode::Success)
    {
        return errorCode;
    }

    loot->MarkTaken();
    (void)zone.Units().RemoveUnit(lootId);
    return EErrorCode::Success;
}
