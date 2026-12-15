#pragma once

#include "Processor/ZoneMsg.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/Ids.h"

// 봉투만 깐다. 소켓 스레드에서 까지 않는 것은 그 연결의 수신 전부가 직렬화되는 자리라서이고, BASIC 에서 까지 않는 것은
// 까기 전에는 주인(playerId)을 모르기 때문이다.
// owner = zoneId 라 한 존의 병렬도는 1 이다: 존에서 가장 좁은 목이라 여기 머무는 시간이 짧아야 한다.
class ZoneNetworkProcessor final : public Core::MessageProcessorBase
{
public:
    ZoneNetworkProcessor(const Common::ZoneId zoneId, Core::SessionHolder& worldLink);

    [[nodiscard]] std::string_view Name() const override { return "ZoneNetwork"; }
    void RegistHandler() override;

private:
    void OnRecvStream(const Core::OwnerId& owner, const RecvStreamBody& body);

    // 이동 예산의 기준 시각(receivedAt)을 여기서 찍는다.
    [[nodiscard]] static FromWorldStreamBody MakeBasicBody(PacketId packetId, Core::SessionId clientSessionId,
                                                           Common::PlayerId playerId,
                                                           std::span<const byte> payloadBytes);

    void PushToBasic(const PacketId packetId, const Core::SessionId clientSessionId,
                     const Common::PlayerId playerId, const std::span<const byte> payloadBytes) const;

    // Echo 는 공유 상태가 필요 없어 여기서 바로 되돌린다: BASIC 까지 보내면 왕복만 는다.
    void ReplyEcho(const Core::SessionId clientSessionId,
                   const std::span<const byte> innerPayloadBytes) const;

    void OnGhostSync(const std::span<const byte> payloadBytes);

    // 한계: 보낸 존의 시각을 그대로 빼므로 같은 PC 의 프로세스끼리만 맞다. 이 레인은 주인이 그 존 하나라 잠그지 않는다.
    struct GhostLatency
    {
        // 0.1ms 칸
        static constexpr int64_t kBucketUs = 100;
        // 100ms 까지, 넘으면 마지막 칸
        static constexpr size_t kBuckets = 1000;

        std::array<uint64_t, kBuckets> buckets{};
        uint64_t count{};
        int64_t sumUs{};
        int64_t maxUs{};
        std::chrono::steady_clock::time_point since{std::chrono::steady_clock::now()};

        void Add(const int64_t latencyUs);
        [[nodiscard]] double PercentileMs(const double ratio) const;
    };
    void RecordGhostLatency(const int64_t sentAtUs);

    const Common::ZoneId _zoneId;
    Core::SessionHolder& _worldLink;
    GhostLatency _ghostLatency;
};
