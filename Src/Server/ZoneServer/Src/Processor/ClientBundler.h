#pragma once

#include "Unit/ClientRoute.h"

#include "Server/Common/Src/Packet/RelayEnvelope.h"

// BROADCAST 레인 하나가 쓰는 Gateway 별 묶음 모음(잠금 없음). 받는 사람 하나에 기록 하나, 묶음이 maxBody 를 넘을 것 같으면
// 그 묶음을 함에 넘기고 새로 시작한다 -- 같은 Gateway 의 묶음은 함에 들어간 순서대로 나가므로 같은 클라이언트의 순서가 지켜진다.
class ClientBundler final
{
public:
    explicit ClientBundler(const uint32_t maxBody) noexcept : _maxBody(maxBody) {}

    // 기록 하나만 든 묶음도 maxBody 를 넘으면 false(아무것도 넣지 않는다).
    [[nodiscard]] bool Add(const std::span<const ClientRoute> targets, const uint16_t innerPacketId,
                           const std::span<const byte> payload, std::vector<byte>& outbox)
    {
        if (!Common::ClientBundleFrame::FitsAlone(payload.size(), _maxBody))
        {
            return false;
        }
        for (const auto& target : targets)
        {
            auto& bundle = BundleFor(target.gatewayLinkId);
            if (!bundle.Fits(payload.size(), _maxBody))
            {
                bundle.MoveTo(outbox);
            }
            bundle.Add(target.clientSessionId, innerPacketId, payload);
        }
        _heldBytes += targets.size() * (Common::kClientBundleRecordHeadBytes + payload.size());
        return true;
    }

    void MoveAllTo(std::vector<byte>& outbox)
    {
        for (auto& bundle : _bundles)
        {
            bundle.MoveTo(outbox);
        }
        _heldBytes = 0;
    }

    // 마지막 MoveAllTo 뒤에 넣은 기록 바이트(함으로 먼저 넘어간 것 포함).
    [[nodiscard]] size_t HeldBytes() const noexcept { return _heldBytes; }

private:
    // Gateway 는 몇 개뿐이라 선형으로 찾는다.
    [[nodiscard]] Common::ClientBundleFrame& BundleFor(const uint64_t gatewayLinkId)
    {
        for (auto& bundle : _bundles)
        {
            if (bundle.GatewayLinkId() == gatewayLinkId)
            {
                return bundle;
            }
        }
        return _bundles.emplace_back(gatewayLinkId);
    }

    const uint32_t _maxBody;
    std::vector<Common::ClientBundleFrame> _bundles;
    size_t _heldBytes{0};
};
