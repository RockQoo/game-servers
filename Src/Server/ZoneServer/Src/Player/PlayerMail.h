#pragma once

#include "Player/PlayerContents.h"
#include "Server/Common/Src/Packet/ClientPackets.h"

// **우편 콘텐츠.** 콘텐츠 하나 = 파일 하나이고, 여기에 그 콘텐츠의 일이 전부 모인다: 패킷 등록과 핸들러, 입장 때 우편함 넣기(Init),
// 만료 틱(HasTickWork/Tick), 우편 태스크의 역연산(Rollback), 입장 스냅샷의 우편(OutSnapshot). 부르는 자리는 PlayerContents.
//
// 전부 static인 이유: 핸들러가 필요로 하는 것은 전부 PlayerContext로 들어온다. 상태를
// 가질 이유가 없고, 가지면 플레이어 레인의 여러 스레드가 공유하는 멤버가 되어 위험해진다.
//
// **핸들러가 롤백을 부르지 않는다.** 실패하면 ZoneUnitOfWork 소멸자가 기록된 태스크를 역순으로
// 훑으며(Player::RollbackUoW) 우편 태스크를 아래 Rollback 에 넘긴다 -- 핸들러마다 "무엇을
// 되돌려야 하는가"를 다시 적으면 추가한 곳과 되돌리는 곳이 갈린다.
class PlayerMail final
{
public:
    PlayerMail() = delete;

    static void Register(PlayerPacketDispatcher& packetDispatcher);

    // 입장 패킷의 우편 목록으로 우편함 칸을 채운다(목록은 옮겨 간다).
    static void Init(Player& player, Common::W2ZEnterZone& packet);

    // 만료된 우편이 있나. 만료가 실패해 미뤄 둔 동안은 묻지도 않는다(MailModel::IsExpiryDue, 읽기 잠금 한 줄).
    [[nodiscard]] static bool HasTickWork(const Player& player, const UnitTickContext& context);

    // 만료된 우편을 지운다. 할 일이 있을 때만, 틱의 작업 단위 안에서 불린다.
    static void Tick(Player& player, const UnitTickContext& context, ZoneUnitOfWork& unitOfWork);

    static void Rollback(Player& player, const Core::ITask& task, Core::RollbackUnitOfWork& sink);

    static void OutSnapshot(const Player& player, Common::Z2CPlayerSnapshot& snapshot);

private:
    static void HandleMailAdd(const PlayerContext& context, Common::C2ZMailAdd&& packet);
    static void HandleMailDel(const PlayerContext& context, const Common::C2ZMailDel& packet);

    // 우편 지급 + 골드 차감을 한 트랜잭션으로 처리한다 -- 모델 두 개에 걸친 변경이라
    // 뒤(골드)에서 실패하면 앞(우편)이 역순으로 되돌아가는 걸 실제로 밟는 경로다.
    static void HandleMailBuy(const PlayerContext& context, Common::C2ZMailBuy&& packet);
};
