#include "pch.h"
#include "Player/PlayerBag.h"

#include "Player/BagModel.h"
#include "Player/Player.h"
#include "Data/GameData.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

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
