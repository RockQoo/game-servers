#include "pch.h"
#include "Player/PlayerBag.h"

#include "Player/BagModel.h"
#include "Player/Player.h"

#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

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
            // 새 묶음을 되돌리는 건 그 묶음(New)을 지우는 것이다.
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
            // 개수는 재화처럼 이전 값(Prev 의 개수)을 그대로 되돌린다.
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
