#pragma once

#include "Processor/ZoneMsg.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

class Player;

// **BASIC 레인**의 처리기. 존 하나의 판단과 예약을 맡는다 -- 담당 존마다 하나씩이다.
//
// **owner 가 playerId 라 같은 존의 서로 다른 사람이 서로 다른 스레드에서 동시에 처리된다.**
// 그래서 이 객체에 사람별 상태를 멤버로 두면 안 된다(핸들러가 받는 것은 전부 스택이다).
//
// 하는 일은 셋이다:
//   입·퇴장   유닛을 만들어 컨테이너에 넣고 빼는 **유일한 자리**
//   내려보내기 그 사람에게 온 패킷을 존 -> 컨테이너 -> 유닛으로 넘긴다
//   존 자신에게 온 것 World 링크가 존에게 직접 보내는 패킷(W2Z)
//
// **틱은 여기서 돌지 않는다.** 적분과 경계 판정은 TICK 레인이 하고, 여기는 그 결과를
// 되돌려 받는 쪽이다 -- 이동 패킷이 아무리 몰려도 박자가 안 흔들리는 이유가 이 분리다.
class ZoneProcessor final : public Core::MessageProcessor
{
public:
    explicit ZoneProcessor(Zone::SPtr zone);

    [[nodiscard]] std::string_view Name() const override { return "Zone"; }
    void RegistHandler() override;

private:
    void OnFromWorldStream(const Core::OwnerId& owner, const FromWorldStreamBody& body);

    // 처치자에게 룻을 바로 넣는다(TICK 이 넘김, Docs/farming.html). 그 사람이 없으면(떠남) 룻은 바닥에 남는다.
    void OnKillLoot(const Core::OwnerId& owner, const KillLootBody& body);

    // ── World 링크가 존에게 직접 보내는 것(W2Z) ───────────────────────────────
    // 누구 것인지·어느 접속인지는 패킷이 아니라 봉투(W2ZPlayerStream)가 말한다. 핸들러는 그 값을 문맥으로 받는다.
    struct WorldStreamContext
    {
        Common::PlayerId playerId;
        Core::SessionId clientSessionId{};
    };

    // 패킷을 가져간다(&&): 우편·재화 목록을 복사하지 않고 새 Player 의 모델로 옮긴다.
    void HandleEnterZone(const WorldStreamContext& context, Common::W2ZEnterZone&& packet);
    void HandleLeaveZone(const WorldStreamContext& context, const Common::W2ZLeaveZone& packet);

    void SendEnterZoneNotify(const Core::SessionId clientSessionId,
                             const Common::PlayerId playerId) const;
    void SendPlayerSnapshot(const Core::SessionId clientSessionId, const Player& player) const;

    // TICK 레인과 같은 것을 가리킨다.
    const Zone::SPtr _zone;

    // 등록은 생성자에서 끝나고 이후로는 읽기 전용이라, 여러 스레드가 동시에 Dispatch 해도
    // 안전하다.
    Core::PacketDispatcher<PacketId, WorldStreamContext> _worldDispatcher;
};
