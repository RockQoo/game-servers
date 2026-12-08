#pragma once

#include "Processor/ZoneMsg.h"
#include "Zone/Zone.h"

#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/Packet/WorldPackets.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"

class Player;

// owner 가 playerId 라 같은 존의 다른 사람이 다른 스레드에서 동시에 돈다: 사람별 상태를 멤버로 두면 안 된다.
// 플레이어를 컨테이너에 넣고 빼는 유일한 자리다(입·퇴장).
class ZoneProcessor final : public Core::MessageProcessor
{
public:
    explicit ZoneProcessor(Zone::SPtr zone);

    [[nodiscard]] std::string_view Name() const override { return "Zone"; }
    void RegistHandler() override;

private:
    void OnFromWorldStream(const Core::OwnerId& owner, const FromWorldStreamBody& body);

    void OnKillLoot(const Core::OwnerId& owner, const KillLootBody& body);

    // 누구 것인지는 패킷이 아니라 봉투(W2ZPlayerStream)가 말해 문맥으로 받는다.
    struct WorldStreamContext
    {
        Common::PlayerId playerId;
        Core::SessionId clientSessionId{};
    };

    // &&: 우편·재화 목록을 복사하지 않고 새 Player 의 모델로 옮긴다.
    void HandleEnterZone(const WorldStreamContext& context, Common::W2ZEnterZone&& packet);
    void HandleLeaveZone(const WorldStreamContext& context, const Common::W2ZLeaveZone& packet);

    void SendEnterZoneNotify(const Core::SessionId clientSessionId,
                             const Common::PlayerId playerId) const;
    void SendPlayerSnapshot(const Core::SessionId clientSessionId, const Player& player) const;

    const Zone::SPtr _zone;

    // 등록은 생성자에서 끝나 그 뒤 읽기 전용이라 여러 BASIC 스레드가 잠금 없이 동시에 Dispatch 한다.
    Core::PacketDispatcher<PacketId, WorldStreamContext> _worldDispatcher;
};
