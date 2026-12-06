#pragma once

#include "Player/PlayerContents.h"

// **가방 콘텐츠**(BagModel). 받는 클라이언트 패킷은 아직 없다 -- 지금 가방에 넣는 길은 룻 줍기(PlayerLoot)뿐이고
// 그 작업 단위 안에서 가방에 넣는다(BASIC 레인 전용, 잠금 없음). 여기에는 가방 자체의 일(입장 때 넣기, 아이템 태스크 되돌리기, 스냅샷)만 있다.
// 가방을 쓰는 요청(버리기·쓰기 등)이 붙으면 그 Register 와 핸들러도 여기에 둔다.
class PlayerBag final
{
public:
    PlayerBag() = delete;

    // 입장 패킷의 아이템 목록으로 가방 칸을 채운다(목록은 옮겨 간다).
    static void Init(Player& player, Common::W2ZEnterZone& packet);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
