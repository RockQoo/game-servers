#pragma once

#include "Player/PlayerContents.h"

// **재화 콘텐츠**(지갑, CurrencyModel). 받는 클라이언트 패킷은 없다 -- 지갑을 바꾸는 요청은 다른 콘텐츠가
// 받고(줍기 PlayerLoot, 우편 구매 PlayerMail) 그 작업 단위 안에서 지갑을 바꾼다(BASIC 레인 전용, 잠금 없음). 여기에는 지갑 자체의 일(입장 때 넣기,
// 재화 태스크 되돌리기, 스냅샷)만 있다.
class PlayerCurrency final
{
public:
    PlayerCurrency() = delete;

    // 입장 패킷의 잔액으로 지갑 칸을 채운다(모델이 고정 필드에 읽어 넣기만 하므로 목록은 그대로 둔다).
    static void Init(Player& player, Common::W2ZEnterZone& packet);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
