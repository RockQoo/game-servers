#include "pch.h"
#include "Player/PlayerShop.h"

#include "Data/GameData.h"
#include "Player/BagModel.h"
#include "Player/CurrencyModel.h"
#include "Player/Player.h"
#include "Player/PlayerBag.h"
#include "Task/ZoneUnitOfWork.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"

namespace
{
    template <typename TPacket>
    void SendResult(const Zone& zone, const Player& player, const TPacket& packet)
    {
        Common::AssertDirection<TPacket, Common::EPacketDirection::Z2C>();
        zone.SendToClient(player.GetClientSessionId(), TPacket::kPacketId, Common::ToBytes(packet));
    }

    // 이 존의 상점 NPC 만 찾는다: 다른 존의 NPC 번호로 사면 거리 검사가 엉뚱한 좌표로 지나간다.
    [[nodiscard]] std::expected<const NpcRow*, EErrorCode> FindShopNear(const Zone& zone, const Player& player, const uint16_t npcId)
    {
        const auto* const npc = GetGameData().Get<NpcRow>(npcId);
        if (npc == nullptr || npc->role != ENpcRole::Shop || npc->zone != zone.GetZoneId())
        {
            return std::unexpected(EErrorCode::NpcNotFound);
        }
        // npcs.csv 좌표는 존 왼쪽 아래 기준이다(spawns.csv 와 같다).
        const auto& def = zone.GetDef();
        const auto at = player.GetPosition();
        const float dx = def.xMin + npc->x - at.x;
        const float dy = def.yMin + npc->y - at.y;
        if (dx * dx + dy * dy > Common::kNpcShopRange * Common::kNpcShopRange)
        {
            return std::unexpected(EErrorCode::NpcTooFar);
        }
        return npc;
    }

    [[nodiscard]] bool Sells(const uint16_t npcId, const Common::ItemTemplateId templateId)
    {
        return std::ranges::any_of(GetGameData().GetAll<NpcShopItemRow>(),
                                   [&](const NpcShopItemRow& row) { return row.npcId == npcId && row.itemId == templateId; });
    }
}

void PlayerShop::Register(PlayerPacketDispatcher& packetDispatcher)
{
    packetDispatcher.Register(&PlayerShop::HandleBuy);
    packetDispatcher.Register(&PlayerShop::HandleSell);
}

void PlayerShop::HandleBuy(const PlayerContext& context, const Common::C2ZNpcShopBuy& packet)
{
    auto& player = context.player;
    ZoneUnitOfWork unitOfWork(packet, &player);
    unitOfWork.OnFinished([&zone = context.zone, &player, packet](const int32_t errorCode) {
        SendResult(zone, player, Common::Z2CNpcShopBuyResult{
            .errorCode = errorCode, .npcId = packet.npcId, .templateId = packet.templateId, .count = packet.count});
    });

    if (unitOfWork.IsFrozen())
    {
        // NPC 는 이 존에 있어 옮긴 존에서는 살 수 없다(줍기와 같다).
        unitOfWork.SetError(EErrorCode::ZoneTransferInProgress);
        return;
    }
    if (packet.count < 1 || packet.count > Common::kMaxShopBuyCount)
    {
        unitOfWork.SetError(EErrorCode::InvalidItemCount);
        return;
    }
    if (const auto npc = FindShopNear(context.zone, player, packet.npcId); !npc)
    {
        unitOfWork.SetError(npc.error());
        return;
    }
    if (!Sells(packet.npcId, packet.templateId))
    {
        unitOfWork.SetError(EErrorCode::ShopItemNotSold);
        return;
    }

    // 상점 품목은 PostLoad 가 사는 값이 있는 아이템만 받았다. 값 x 개수는 kMaxShopBuyCount 상한이라 넘치지 않는다.
    const auto* const item = GetGameData().Get<ItemRow>(packet.templateId);
    const int64_t price = static_cast<int64_t>(item->buyPrice) * packet.count;

    // 아이템을 먼저 넣고 골드를 나중에 깎는다: 골드가 모자라면 넣은 묶음을 역순으로 되돌린다(우편 구매와 같은 길).
    if (const auto errorCode = PlayerBag::AddItem(player, context.zone, packet.templateId, packet.count, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
    if (const auto errorCode = player.Get<CurrencyModel>().DecCurrency(ECurrencyType::Gold, price, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
    }
}

void PlayerShop::HandleSell(const PlayerContext& context, const Common::C2ZNpcShopSell& packet)
{
    auto& player = context.player;
    int64_t gold = 0;
    ZoneUnitOfWork unitOfWork(packet, &player);
    unitOfWork.OnFinished([&zone = context.zone, &player, &gold, packet](const int32_t errorCode) {
        SendResult(zone, player, Common::Z2CNpcShopSellResult{
            .errorCode = errorCode, .itemId = packet.itemId, .count = packet.count,
            .gold = errorCode == static_cast<int32_t>(EErrorCode::Success) ? gold : 0});
    });

    // 파는 곳은 NPC 와의 거리를 보지 않는다(패킷에 NPC 가 없다): 가방에서 바로 판다.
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
    const auto* const item = GetGameData().Get<ItemRow>(stack->templateId);
    if (item == nullptr || item->sellPrice <= 0)
    {
        unitOfWork.SetError(EErrorCode::ItemNotSellable);
        return;
    }

    const int64_t price = static_cast<int64_t>(item->sellPrice) * std::max(packet.count, 0);
    // RemoveCount 가 count 범위(1 ~ 가진 수)를 본다. stack 은 여기서 무효가 될 수 있어 뒤에서 쓰지 않는다.
    if (const auto errorCode = bag.RemoveCount(packet.itemId, packet.count, unitOfWork); errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
    if (const auto errorCode = player.Get<CurrencyModel>().AddCurrency(ECurrencyType::Gold, price, unitOfWork);
        errorCode != EErrorCode::Success)
    {
        unitOfWork.SetError(errorCode);
        return;
    }
    gold = price;
}
