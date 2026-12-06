#include "pch.h"
#include "Player/PlayerCurrency.h"

#include "Player/CurrencyModel.h"
#include "Player/Player.h"

#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Common/Src/TaskKind.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

void PlayerCurrency::Init(Player& player, Common::W2ZEnterZone& packet)
{
    player.AddModel<CurrencyModel>(packet.currencies);
}

void PlayerCurrency::Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink)
{
    if (static_cast<Common::ETaskType>(task.Kind()) != Common::ETaskType::CurrencyUpdate)
    {
        LOG.Error(ELogCategory::Zone, "되돌릴 줄 모르는 태스크 -- 메모리와 DB가 어긋난다")
            .KV("TaskKind", task.Kind());
        return;
    }

    // Prev를 그대로 되돌린다. 검증할 게 없어서(이전 값은 방금까지 유효했던
    // 값이다) 실패할 수 없고, 그게 값 복원 방식을 고른 이유다.
    const auto& prev = static_cast<const Common::CurrencyUpdateTask&>(task).Value().Prev();
    if (const auto errorCode = player.Get<CurrencyModel>().SetCurrency(prev.type, prev.amount, sink);
        errorCode != EErrorCode::Success)
    {
        LOG.Error(ELogCategory::Zone, "재화 롤백 실패 -- 메모리와 DB가 어긋난다")
            .KV("CurrencyType", static_cast<uint32_t>(prev.type))
            .KV("PrevValue", prev.amount).KV("ErrorCode", static_cast<int32_t>(errorCode));
    }
}

void PlayerCurrency::OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot)
{
    snapshot.currencies = player.Get<CurrencyModel>().Snapshot();
}
