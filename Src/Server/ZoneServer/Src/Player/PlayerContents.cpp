#include "pch.h"
#include "Player/PlayerContents.h"

#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/LevelModel.h"
#include "Player/MailModel.h"
#include "Player/Player.h"
#include "Player/PlayerBag.h"
#include "Player/PlayerCurrency.h"
#include "Player/PlayerLevel.h"
#include "Player/PlayerLoot.h"
#include "Player/PlayerMail.h"
#include "Player/PlayerShop.h"
#include "Task/ZoneUnitOfWork.h"

#include "Server/Core/Src/Task/ITask.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

// 모델은 칸마다 하나씩이다(SlotArray::Find 의 static_cast 가 기대는 전제). 모델을 늘리면 여기에도 한 줄.
static_assert(IsEachSlotCoveredOnce<EPlayerModel, MailModel, CurrencyModel, BagModel, LevelModel>());

void PlayerContents::Register(PlayerPacketDispatcher& packetDispatcher)
{
    PlayerMail::Register(packetDispatcher);
    PlayerLoot::Register(packetDispatcher);
    PlayerBag::Register(packetDispatcher);
    PlayerShop::Register(packetDispatcher);
}

void PlayerContents::Init(Player& player, Common::W2ZEnterZone& packet)
{
    PlayerMail::Init(player, packet);
    PlayerCurrency::Init(player, packet);
    PlayerBag::Init(player, packet);
    PlayerLevel::Init(player, packet);
}

void PlayerContents::Tick(Player& player, const UnitTickContext& context)
{
    // 틱에 할 일이 있는 콘텐츠는 지금 우편뿐이다.
    if (!PlayerMail::HasTickWork(player, context))
    {
        return;
    }

    ZoneUnitOfWork unitOfWork(&player);
    if (unitOfWork.IsFrozen())
    {
        // 만료 같은 틱의 일은 다음에 들어갈 존이 이어서 한다.
        return;
    }

    PlayerMail::Tick(player, context, unitOfWork);
}

void PlayerContents::Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink)
{
    switch (Common::CategoryOf(task.Kind()))
    {
    case Common::ETaskCategory::Mail:
        PlayerMail::Rollback(player, task, sink);
        break;
    case Common::ETaskCategory::Currency:
        PlayerCurrency::Rollback(player, task, sink);
        break;
    case Common::ETaskCategory::Item:
        PlayerBag::Rollback(player, task, sink);
        break;
    case Common::ETaskCategory::Level:
        PlayerLevel::Rollback(player, task, sink);
        break;
    default:
        LogUnknownRollback(task);
        break;
    }
}

void PlayerContents::LogUnknownRollback(const Core::ITask& task)
{
    LOG.Error(ELogCategory::Zone, "되돌릴 줄 모르는 태스크 -- 메모리와 DB가 어긋난다")
        .KV("TaskKind", task.Kind());
}

void PlayerContents::OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot)
{
    PlayerMail::OutSnapshot(player, snapshot);
    PlayerCurrency::OutSnapshot(player, snapshot);
    PlayerBag::OutSnapshot(player, snapshot);
    PlayerLevel::OutSnapshot(player, snapshot);
}
