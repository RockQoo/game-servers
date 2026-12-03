#pragma once

#include "Processor/ZoneMsg.h"

#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Common/Src/Ids.h"

// **LB 레인**의 처리기. 존 하나의 World 링크 수신구다 -- 연결이 zoneId 하나당 하나라
// 이 처리기도 담당 존마다 하나씩이다.
//
// **하는 일은 봉투를 까는 것뿐이다.** 상태가 없고, 유닛도 로스터도 보지 않는다.
// 깐 뒤에는 주인(playerId)을 붙여 BASIC 레인으로 넘긴다 -- 그 한 줄이 이 레인의 존재
// 이유다. 소켓 스레드에서 봉투를 까지 않는 것은 그쪽이 그 연결의 수신 전부를 직렬화하는
// 자리라 무거워지면 안 되기 때문이고, BASIC 에서 까지 않는 것은 **까기 전에는 주인을
// 모르기 때문**이다(주인이 봉투 안에 있다).
//
// **owner 가 링크 세션 id 라 이 레인의 병렬도는 그 존의 연결 수, 곧 1이다.** 레인 수를
// 늘려도 한 존의 수신은 한 레인으로만 간다. 그래서 여기 머무는 시간이 짧아야 하고,
// 구조적으로 존에서 가장 좁은 목이라 측정 대상이다.
class ZoneNetworkProcessor final : public Core::MessageProcessor
{
public:
    ZoneNetworkProcessor(const Common::ZoneId zoneId, Core::SessionHolder& worldLink);

    [[nodiscard]] std::string_view Name() const override { return "ZoneNetwork"; }
    void RegistHandler() override;

private:
    void OnRecvStream(const Core::OwnerId& owner, const RecvStreamBody& body);

    // 봉투를 깐 결과를 그 사람의 BASIC 레인으로 넘긴다.
    void PushToBasic(const PacketId packetId, const Core::SessionId clientSessionId,
                     const Common::PlayerId playerId, const std::span<const byte> payload) const;

    // Echo 는 공유 상태가 필요 없어서 여기서 바로 되돌린다 -- BASIC 까지 보내면 왕복만
    // 늘고 답은 같다.
    void ReplyEcho(const Core::SessionId clientSessionId,
                   const std::span<const byte> innerPayload) const;

    // 옆 존의 고스트 조각. 지연을 재고 TICK 레인으로 넘긴다.
    void OnGhostSync(const std::span<const byte> payload);

    // 고스트 조각이 보낸 존을 떠나 여기 닿기까지 걸린 시간(경로 A = 존 -> World -> 존). 10초마다 로그 한 줄로 남기고 비운다.
    // 같은 PC 의 두 프로세스면 벽시계가 같아 그대로 뺀다. 이 레인은 주인이 그 존 하나라 잠그지 않는다.
    struct GhostLatency
    {
        static constexpr int64_t kBucketUs = 100;   // 0.1ms 칸
        static constexpr size_t kBuckets = 1000;    // 100ms 까지, 넘으면 마지막 칸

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
