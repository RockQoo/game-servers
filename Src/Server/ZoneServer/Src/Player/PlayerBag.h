#pragma once

#include "Player/PlayerContents.h"
#include "Player/PlayerContext.h"

#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Packet/ClientPackets.h"
#include "Server/Common/Src/ItemInfo.h"

struct ItemRow;

namespace Core
{
    class UnitOfWork;
}

class Zone;

// 가방에 넣는 길(줍기·상점)은 모두 AddItem 을 지난다: 표(items.csv)에 있는 번호인지와 묶음 상한을 한 곳에서 정한다.
// 물약 먹기(C2ZItemUse)도 가방 일이라 여기 있다.
class PlayerBag final
{
public:
    PlayerBag() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

    // 묶이지 않는 아이템(stackable 0)은 한 칸에 하나, 묶이는 것은 zone.cfg bag.max_stack.
    [[nodiscard]] static int32_t StackLimitOf(const ItemRow& item, const Zone& zone) noexcept;

    // 전제: 그 사람 BASIC 레인. 표에 없는 번호는 UnknownItemType.
    [[nodiscard]] static EErrorCode AddItem(Player& player, const Zone& zone, const Common::ItemTemplateId templateId, const int32_t count,
                                            Core::UnitOfWork& unitOfWork);

    static void Init(Player& player, Common::W2ZEnterZone& packet);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);

private:
    static void HandleItemUse(const PlayerContext& context, const Common::C2ZItemUse& packet);
};
