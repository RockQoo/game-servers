#pragma once

#include "Player/PlayerContext.h"

namespace Common
{
    struct W2ZEnterZone;
    struct Z2CPlayerSnapshot;
}

namespace Core
{
    class ITask;
    class RollbackUnitOfWork;
}

struct UnitTickContext;
class ZoneUnitOfWork;

// **플레이어 콘텐츠를 차례로 부르는 자리.** 콘텐츠 파일(PlayerMail·PlayerCurrency·PlayerBag·PlayerLevel·PlayerLoot)마다 있는 함수를
// PlayerContents.cpp 가 하나씩 이름으로 부른다. Player 는 모델 칸만 들고 콘텐츠를 모르고, 입장 처리(ZoneProcessor)도 아래 함수 하나씩만 부른다.
// 콘텐츠 파일은 전부 static 이고 상태가 없다(핸들러가 필요한 것은 전부 인자로 들어온다). 콘텐츠를 늘리면 그 파일을 만들고 여기 .cpp 의
// 해당 함수에 한 줄씩 넣는다(모델이 있으면 EPlayerModel 에도 한 줄).
class PlayerContents final
{
public:
    PlayerContents() = delete;

    // 기동 때 한 번(PlayerStreamHandler::Init).
    static void Register(PlayerPacketDispatcher& packetDispatcher);

    // 새로 들어온 Player 의 모델 칸을 전부 채운다. **존에 넣기(AddUnit) 전에** 부른다 -- 그 사이를 다른 레인이 볼 수 없어서 빈 칸이
    // 보이는 틈이 없다. 되돌아온 입장(이미 있는 Player)에는 부르지 않는다(살아 있는 Player 가 권위다, ZoneProcessor::HandleEnterZone).
    // 패킷의 목록은 모델로 옮겨 간다(&).
    static void Init(Player& player, Common::W2ZEnterZone& packet);

    // **TICK 레인, 다른 플레이어와 동시에.** "이번 틱에 할 일이 있나"(HasTickWork)를 먼저 묻고, 없으면 작업 단위를 열지 않는다
    // (열 때마다 RUID 하나를 태우는데 할 일이 없는 틱이 압도적으로 많다). 있으면 **한 틱에 작업 단위 하나**다.
    static void Tick(Player& player, const UnitTickContext& context);

    // 태스크 하나를 그 분류(Common::CategoryOf)의 콘텐츠 파일이 되돌린다. 모르는 분류·종류는 로그만 남긴다(메모리와 DB가 어긋난다).
    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    // 입장 스냅샷(Z2CPlayerSnapshot)을 콘텐츠마다 채운다. 잠금 있는 모델은 콘텐츠마다 한 문장씩이다(한 식 두 잠금이 되지 않게).
    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);
};
