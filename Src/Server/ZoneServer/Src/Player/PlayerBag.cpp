#include "pch.h"
#include "Player/PlayerBag.h"

#include "Player/BagModel.h"
#include "Player/Player.h"
#include "Data/GameData.h"
#include "Task/ZoneUnitOfWork.h"
#include "Unit/CombatComponent.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"
#include "Server/Common/Src/Packet/Wire.h"

void PlayerBag::Register(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&PlayerBag::HandleItemUse);
}

void PlayerBag::HandleItemUse(const PlayerContext& context, const Common::C2ZItemUse& packet)
{
    auto& player = context.player;
    auto& zone = context.zone;
    Common::ItemTemplateId used = Common::kNoItem;
    std::optional<CombatComponent::ResourceView> healed;
    const ItemRow* healItem = nullptr;
    ZoneUnitOfWork unitOfWork(packet, &player);
    // 찬 HP·MP 는 결과 코드와 관계없이 알린다: 실패해도 되돌리지 않는 값이라 화면이 실제 값과 맞게.
    // MP 는 결과 앞에 닿지만 HP 는 둘레 묶음이라 결과 뒤에 닿을 수 있다(CombatComponent::NotifyHp).
    // 재현: ZoneFlowShopTest.TaskWriteFailureReturnsThePotionButKeepsTheHeal
    unitOfWork.OnFinished([&zone, &player, &used, &healed, &healItem, packet](const int32_t errorCode) {
        // 통지가 던져도(할당) 결과는 보낸다: 보조 통지 실패가 요청 결과 누락이 되지 않게.
        // 재현: ZoneFlowShopTest.ThrowingHealNotifyStillSendsTheResult
        try
        {
            if (healed && healItem != nullptr)
            {
                if (healItem->hp > 0)
                {
                    CombatComponent::NotifyHp(zone, player, healed->hp);
                }
                if (healItem->mp > 0)
                {
                    CombatComponent::SendMp(zone, player, healed->mp);
                }
            }
        }
        catch (...)
        {
            try
            {
                LOG.Error(ELogCategory::Zone, "물약으로 찬 HP·MP 통지 예외 -- 결과는 그대로 보낸다").KV("PlayerId", player.GetPlayerId());
            }
            catch (...)
            {
            }
        }
        const Common::Z2CItemUseResult result{
            .errorCode = errorCode, .itemId = packet.itemId,
            .templateId = errorCode == static_cast<int32_t>(EErrorCode::Success) ? used : Common::kNoItem};
        Common::AssertDirection<Common::Z2CItemUseResult, Common::EPacketDirection::Z2C>();
        zone.SendToClient(player.GetClientSessionId(), Common::Z2CItemUseResult::kPacketId, Common::ToBytes(result));
    });

    if (unitOfWork.IsFrozen())
    {
        unitOfWork.SetError(EErrorCode::ZoneTransferInProgress);
        return;
    }

    auto& bag = player.Get<BagModel>();
    const auto* const stack = bag.Find(packet.itemId);
    if (stack == nullptr)
    {
        unitOfWork.SetError(EErrorCode::ItemNotFound);
        return;
    }
    const auto templateId = stack->templateId;
    const auto* const item = GetGameData().Get<ItemRow>(templateId);
    if (item == nullptr || item->itemType != EItemType::Potion)
    {
        unitOfWork.SetError(EErrorCode::ItemNotUsable);
        return;
    }

    if (const auto errorCode = bag.RemoveCount(packet.itemId, 1, unitOfWork); errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
    // 쓰러졌거나 하나도 차지 않으면 오류로 물약이 되돌아간다(확인과 채우기가 전투 칸 한 잠금).
    // HP·MP 는 작업 단위의 태스크가 아니라(저장하지 않는 값) 판정 앞 실패(바이트 단계)에도 되돌리지 않는다.
    const auto heal = player.Get<CombatComponent>().WLock()->TryHeal(item->hp, item->mp);
    if (!heal)
    {
        unitOfWork.SetError(heal.error() == CombatComponent::EHealRefusal::Dead ? EErrorCode::ItemUserDead : EErrorCode::ItemNoEffect);
        return;
    }
    healed = *heal;
    healItem = item;
    used = templateId;
}

int32_t PlayerBag::StackLimitOf(const ItemRow& item, const Zone& zone) noexcept
{
    return item.stackable != 0 ? zone.GetLimits().maxItemStack : 1;
}

EErrorCode PlayerBag::AddItem(Player& player, const Zone& zone, const Common::ItemTemplateId templateId, const int32_t count,
                              Core::UnitOfWork& unitOfWork)
{
    const auto* const item = GetGameData().Get<ItemRow>(templateId);
    if (item == nullptr)
    {
        return EErrorCode::UnknownItemType;
    }
    return player.Get<BagModel>().AddItem(templateId, count, StackLimitOf(*item, zone), unitOfWork);
}

void PlayerBag::Init(Player& player, Common::W2ZEnterZone& packet)
{
    player.AddModel<BagModel>(std::move(packet.items));
}

void PlayerBag::Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink)
{
    switch (static_cast<Common::ETaskType>(task.Kind()))
    {
    case Common::ETaskType::ItemAdd:
        {
            const auto& info = static_cast<const Common::ItemAddTask&>(task).Value().New();
            if (const auto errorCode = player.Get<BagModel>().RemoveStack(info.itemId, sink);
                errorCode != EErrorCode::Success)
            {
                LOG.Error(ELogCategory::Zone, "아이템 추가 롤백 실패 -- 메모리와 DB가 어긋난다")
                    .KV("ItemId", info.itemId).KV("ErrorCode", static_cast<int32_t>(errorCode));
            }
        }
        break;

    case Common::ETaskType::ItemCount:
        {
            const auto& prev = static_cast<const Common::ItemCountTask&>(task).Value().Prev();
            if (const auto errorCode = player.Get<BagModel>().SetCount(prev.itemId, prev.count, sink);
                errorCode != EErrorCode::Success)
            {
                LOG.Error(ELogCategory::Zone, "아이템 개수 롤백 실패 -- 메모리와 DB가 어긋난다")
                    .KV("ItemId", prev.itemId).KV("ErrorCode", static_cast<int32_t>(errorCode));
            }
        }
        break;

    case Common::ETaskType::ItemDel:
        player.Get<BagModel>().RestoreStack(static_cast<const Common::ItemDelTask&>(task).Value().Prev(), sink);
        break;

    default:
        LOG.Error(ELogCategory::Zone, "되돌릴 줄 모르는 태스크 -- 메모리와 DB가 어긋난다")
            .KV("TaskKind", task.Kind());
        break;
    }
}

void PlayerBag::OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot)
{
    snapshot.items = player.Get<BagModel>().Snapshot();
}
