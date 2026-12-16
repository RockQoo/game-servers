#include "pch.h"
#include "Processor/BroadcastProcessor.h"

#include "Server/Core/Src/Network/Session.h"

BroadcastProcessor::BroadcastProcessor(const Common::ZoneId zoneId, Core::SessionHolder& worldLink,
                                       const uint32_t maxSendBody, ZonePerf& perf)
    : _zoneId(zoneId)
    , _worldLink(worldLink)
    , _perf(perf)
    , _bundler(maxSendBody)
{
}

void BroadcastProcessor::RegistHandler()
{
    Regist(EZoneMsg::Fanout, &BroadcastProcessor::OnFanout);
    Regist(EZoneMsg::FanoutFlush, &BroadcastProcessor::OnFanoutFlush);
}

void BroadcastProcessor::OnFanout(const Core::OwnerId& /*owner*/, const FanoutBody& body)
{
    // 링크 세션과 같은 상한으로 본다: Session::SendFrames 가 같은 값으로 다시 보므로 여기서 걸러야 묶음째 버려지지 않는다.
    const auto heldBefore = _bundler.HeldBytes();
    if (!_bundler.TryAdd(body.targets, static_cast<uint16_t>(body.innerPacketId), body.payloadBytes, _outboxBytes))
    {
        // 그 한 통만 버린다: 이 존의 팬아웃 전체가 멈추지 않게.
        LOG.Error(ELogCategory::Zone, "팬아웃 프레임이 너무 커서 버린다")
            .KV("Zone", _zoneId).KV("InnerPacketId", static_cast<uint16_t>(body.innerPacketId))
            .KV("PayloadSize", body.payloadBytes.size());
        return;
    }
    _perf.AddFanout(body.targets.size(), _bundler.HeldBytes() - heldBefore);

    if (_bundler.HeldBytes() >= kFlushThresholdBytes)
    {
        Flush();
    }
}

void BroadcastProcessor::OnFanoutFlush(const Core::OwnerId& /*owner*/)
{
    Flush();
}

void BroadcastProcessor::Flush()
{
    _bundler.MoveAllTo(_outboxBytes);
    if (_outboxBytes.empty())
    {
        return;
    }

    const auto worldSession = _worldLink.Get();
    if (!worldSession)
    {
        // 들고 있어봐야 재연결 뒤에는 낡은 통지라 버린다.
        _outboxBytes.clear();
        return;
    }

    worldSession->SendFrames(_outboxBytes);
    _outboxBytes.clear();
}
