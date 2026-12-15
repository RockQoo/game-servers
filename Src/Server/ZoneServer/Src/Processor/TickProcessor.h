#pragma once

#include "Processor/ZoneMsg.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"

class Player;

// 상태는 Zone 에 있어 같은 Zone 을 BASIC 의 ZoneProcessor 와 나눠 본다.
// 로스터를 바꾸지 않는다: 경계를 넘은 사람은 World 에 요청만 하고 빠지는 것은 World 의 퇴장이 BASIC 에 왔을 때다
// (같은 프로세스라고 질러가면 이동 경로가 두 벌이 된다).
class TickProcessor final : public Core::MessageProcessorBase
{
public:
    explicit TickProcessor(Zone::SPtr zone);

    [[nodiscard]] std::string_view Name() const override { return "Tick"; }
    void RegistHandler() override;

    // 테스트도 이것으로 넣으려고 공개한다.
    [[nodiscard]] static KillLootBody ToKillLootBody(KillLoot&& killLoot);
    [[nodiscard]] static Common::Z2WZoneTransfer ToZoneTransfer(Common::ZoneId from, const Player& player, float x,
                                                                float y);

private:
    void OnZoneTick(const Core::OwnerId& owner, const ZoneTickBody& body);
    void OnGhostSync(const Core::OwnerId& owner, const Common::W2ZGhostSync& sync);

    void RequestZoneTransfer(const Common::UnitId unitId, const float x, const float y) const;

    const Zone::SPtr _zone;
};
