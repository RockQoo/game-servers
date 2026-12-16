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
    [[nodiscard]] bool TryAdd(const std::span<const ClientRoute> targets, const uint16_t innerPacketId,
                              const std::span<const byte> payloadBytes, std::vector<byte>& outboxBytes)
    {
        if (!Common::ClientBundleFrame::CanFitAlone(payloadBytes.size(), _maxBody))
        {
            return false;
        }
        for (const auto& target : targets)
        {
            auto& slot = SlotFor(target.gatewayLinkId);
            slot.idleFlushes = 0;
            if (!slot.bundle.CanFit(payloadBytes.size(), _maxBody))
            {
                slot.bundle.MoveTo(outboxBytes);
            }
            slot.bundle.Add(target.clientSessionId, innerPacketId, payloadBytes);
        }
        _heldBytes += targets.size() * (Common::kClientBundleRecordHeadBytes + payloadBytes.size());
        return true;
    }

    void MoveAllTo(std::vector<byte>& outboxBytes)
    {
        for (auto& slot : _slots)
        {
            if (slot.bundle.IsEmpty())
            {
                ++slot.idleFlushes;
            }
            slot.bundle.MoveTo(outboxBytes);
        }
        std::erase_if(_slots, [](const Slot& slot) { return slot.idleFlushes >= kIdleFlushesBeforeRelease; });
        _heldBytes = 0;
    }

    // 마지막 MoveAllTo 뒤에 넣은 기록 바이트(함으로 먼저 넘어간 것 포함).
    [[nodiscard]] size_t HeldBytes() const noexcept { return _heldBytes; }

    [[nodiscard]] size_t BundleSlotCount() const noexcept { return _slots.size(); }
    [[nodiscard]] static constexpr uint32_t IdleFlushesBeforeRelease() noexcept { return kIdleFlushesBeforeRelease; }

private:
    // 틱(50ms)마다 비우므로 100번 = 약 5초. 끊긴 Gateway 의 칸이 다 쓴 함 버퍼(1MB 넘게 자란 것)를 계속 쥐지 않게.
    static constexpr uint32_t kIdleFlushesBeforeRelease = 100;

    struct Slot
    {
        Common::ClientBundleFrame bundle;
        uint32_t idleFlushes{0};
    };

    // Gateway 는 몇 개뿐이라 선형으로 찾는다.
    [[nodiscard]] Slot& SlotFor(const uint64_t gatewayLinkId)
    {
        for (auto& slot : _slots)
        {
            if (slot.bundle.GatewayLinkId() == gatewayLinkId)
            {
                return slot;
            }
        }
        return _slots.emplace_back(Slot{Common::ClientBundleFrame{gatewayLinkId}});
    }

    const uint32_t _maxBody;
    std::vector<Slot> _slots;
    size_t _heldBytes{0};
};
