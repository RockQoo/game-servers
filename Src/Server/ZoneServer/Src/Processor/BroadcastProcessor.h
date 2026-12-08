#pragma once

#include "Processor/ZoneMsg.h"
#include "Zone/ZonePerf.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/Ids.h"

// 컨테이너를 보지 않는다: 대상 목록은 보내는 쪽(BASIC/TICK)이 만든 사본이다. 로스터를 다시 훑으면 이 레인이 존 잠금에 묶인다.
// 프레임을 함에 모았다가 비우기 만기에 한 번에 소켓에 넣는다: 건건이 보내면 같은 소켓에 초당 수십만 번 쓴다.
// owner = zoneId: 같은 존의 편지는 보낸 순서대로 나가야 한다.
class BroadcastProcessor final : public Core::MessageProcessor
{
public:
    // 전제: perf 를 가진 존(Zone)이 이 처리기보다 오래 산다(ZoneApp 이 레인을 먼저 버린다).
    BroadcastProcessor(const Common::ZoneId zoneId, Core::SessionHolder& worldLink, const uint32_t maxSendBody, ZonePerf& perf);

    [[nodiscard]] std::string_view Name() const override { return "Broadcast"; }
    void RegistHandler() override;

private:
    void OnFanout(const Core::OwnerId& owner, const FanoutBody& body);
    void OnFanoutFlush(const Core::OwnerId& owner);

    void Flush();

    // 만기를 기다리지 않고 비우는 선: 만기가 밀리는 동안 계속 쌓이면 메모리 상한이 없다.
    static constexpr size_t kFlushThresholdBytes = 1 * 1024 * 1024;

    const Common::ZoneId _zoneId;
    const uint32_t _maxSendBody;
    Core::SessionHolder& _worldLink;
    ZonePerf& _perf;

    // 이 레인 전용이라 잠금이 없다.
    std::vector<byte> _outbox;
};
