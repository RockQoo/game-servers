#pragma once

#include "Player/PlayerContext.h"
#include "Server/Core/Src/Sync/RwLocked.h"
#include "Server/Common/Src/ErrorCode.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// **룻 줍기의 요청 처리기.** 콘텐츠 하나 = 파일 하나. 모델이 없어 Register 뿐이고, 넣는 일은 지갑·가방 모델에 한다
// (되돌리기·스냅샷도 그 모델의 콘텐츠 파일 PlayerCurrency·PlayerBag 몫이다).
//
// 줍기 하나가 UnitOfWork 하나다: 골드면 지갑(CurrencyUpdateTask), 아이템이면 가방(ItemAddTask 또는 ItemCountTask).
// 성공하면 그 태스크가 World(DB)와 그 클라이언트(Z2CTaskResult)로 같이 나가고, 실패하면 오류 코드만 간다.
//
// **처치 즉시 지급**(GrantKillLoot, Docs/farming.html)도 같은 길이다: 룻 하나가 UnitOfWork 하나(줍기와 같다, 리뷰 R2·C1-02),
// 같은 룻 칸 잠금·같은 지갑/가방 함수(TakeLoot). 다른 점은 거리를 보지 않고(처치자는 멀리서 죽였을 수 있다), 못 넣은 룻은 오류로
// 되돌리지 않고 바닥에 그대로 둔다(가방이 참 -- 지금 줍기와 같다). 요청 패킷이 없으니 결과의 requestPacketId 는 0 이다.
class LootComponent;
class ZoneUnitOfWork;

class PlayerLoot final
{
public:
    PlayerLoot() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

    // **그 사람의 BASIC 레인에서만**(지갑·가방은 BASIC 전용, Player.h). 그 사람이 죽인 몬스터의 룻(바닥에 있는 룻 유닛)을 바로 넣는다.
    // 존 이동 중이거나 죽어 있으면 아무것도 넣지 않는다. 넣은 것만 바닥에서 빠지고 나머지는 남아 누구든 주울 수 있다.
    static void GrantKillLoot(Player& player, Zone& zone, std::span<const Common::UnitId> loots);

private:
    static void HandlePickup(const PlayerContext& context, const Common::C2ZPickup& packet);

    // 룻 칸 쓰기 잠금 안에서 확인 -> 넣기 -> 표시 -> 바닥에서 빼기. 줍기와 즉시 지급이 같이 쓴다. 넣지 못하면 표시하지 않아 룻이 남는다.
    [[nodiscard]] static EErrorCode TakeLoot(Player& player, Zone& zone, const Common::UnitId lootId,
                                            Core::RwLocked<LootComponent>& lootSlot, ZoneUnitOfWork& unitOfWork);
};
