#include "pch.h"
#include "Processor/ZoneNetworkProcessor.h"

#include "Processor/ProcessorIds.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZoneLinkPackets.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

namespace
{
    constexpr double kUsPerMs = 1000.0;
    // 고스트 지연 로그의 백분위
    constexpr double kP50Ratio = 0.50;
    constexpr double kP99Ratio = 0.99;
}

ZoneNetworkProcessor::ZoneNetworkProcessor(const Common::ZoneId zoneId, Core::SessionHolder& worldLink)
    : _zoneId(zoneId)
    , _worldLink(worldLink)
{
}

void ZoneNetworkProcessor::RegistHandler()
{
    Regist(EZoneMsg::OnRecvStream, &ZoneNetworkProcessor::OnRecvStream);
}

void ZoneNetworkProcessor::OnRecvStream(const Core::OwnerId& /*owner*/, const RecvStreamBody& body)
{
    // 옆 존의 고스트 조각만 사람 단위가 아니다.
    if (body.packetId == PacketId::W2ZGhostSync)
    {
        OnGhostSync(body.payloadBytes);
        return;
    }

    // 나머지는 전부 사람 단위 봉투다(입장·퇴장 지시도, 클라이언트 원본도).
    if (body.packetId != PacketId::W2ZPlayerStream)
    {
        LOG.Warning(ELogCategory::Zone, "존이 받을 줄 모르는 패킷, 버림")
            .KV("Zone", _zoneId).KV("PacketId", static_cast<uint16_t>(body.packetId));
        return;
    }

    Common::W2ZPlayerStream packet;
    if (!packet.TryParse(body.payloadBytes))
    {
        LOG.Warning(ELogCategory::Zone, "봉투가 덜 왔다, 버림")
            .KV("Zone", _zoneId).KV("Size", body.payloadBytes.size());
        return;
    }

    const auto innerPacketId = static_cast<PacketId>(packet.envelope.innerPacketId);
    const Core::SessionId clientSessionId = packet.envelope.clientSessionId;

    if (innerPacketId == PacketId::C2ZEcho)
    {
        ReplyEcho(clientSessionId, packet.innerPayloadBytes);
        return;
    }

    PushToBasic(innerPacketId, clientSessionId, Common::PlayerId{packet.envelope.playerId}, packet.innerPayloadBytes);
}

void ZoneNetworkProcessor::OnGhostSync(const std::span<const byte> payloadBytes)
{
    Common::W2ZGhostSync sync;
    if (!Common::TryFromBytes(sync, payloadBytes))
    {
        LOG.Warning(ELogCategory::Zone, "고스트 조각을 읽을 수 없다, 버림")
            .KV("Zone", _zoneId).KV("Size", payloadBytes.size());
        return;
    }

    RecordGhostLatency(sync.sentAtUs);

    const auto target = Ids().ZoneTarget(_zoneId);
    Core::PushMsg<Core::EProducerType::Tick>(EZoneMsg::GhostSync, target.tick, target.tickOwner, std::move(sync));
}

void ZoneNetworkProcessor::GhostLatency::Add(const int64_t latencyUs)
{
    const auto clamped = std::max<int64_t>(latencyUs, 0);
    ++buckets[std::min(static_cast<size_t>(clamped / kBucketUs), kBuckets - 1)];
    ++count;
    sumUs += clamped;
    maxUs = std::max(maxUs, clamped);
}

double ZoneNetworkProcessor::GhostLatency::PercentileMs(const double ratio) const
{
    // 그 칸의 위쪽 끝을 답한다(0.1ms 단위로 올림).
    const auto wanted = static_cast<uint64_t>(std::ceil(static_cast<double>(count) * ratio));
    uint64_t seen = 0;
    for (size_t index = 0; index < kBuckets; ++index)
    {
        seen += buckets[index];
        if (seen >= wanted)
        {
            return static_cast<double>((index + 1) * kBucketUs) / kUsPerMs;
        }
    }
    return static_cast<double>(kBuckets * kBucketUs) / kUsPerMs;
}

void ZoneNetworkProcessor::RecordGhostLatency(const int64_t sentAtUs)
{
    const auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    _ghostLatency.Add(nowUs - sentAtUs);

    constexpr auto kReportInterval = std::chrono::seconds(10);
    if (std::chrono::steady_clock::now() - _ghostLatency.since < kReportInterval)
    {
        return;
    }

    // 줄 이름·키는 CLAUDE.md 고스트 절에 적혀 있다(바꾸면 같이 고친다).
    LOG.Info(ELogCategory::Zone, "고스트 지연")
        .KV("Zone", _zoneId).KV("Count", _ghostLatency.count)
        .KV("AvgMs", static_cast<double>(_ghostLatency.sumUs) / static_cast<double>(_ghostLatency.count) / kUsPerMs)
        .KV("P50Ms", _ghostLatency.PercentileMs(kP50Ratio))
        .KV("P99Ms", _ghostLatency.PercentileMs(kP99Ratio))
        .KV("MaxMs", static_cast<double>(_ghostLatency.maxUs) / kUsPerMs);
    _ghostLatency = GhostLatency{};
}

FromWorldStreamBody ZoneNetworkProcessor::MakeBasicBody(const PacketId packetId, const Core::SessionId clientSessionId,
                                                        const Common::PlayerId playerId,
                                                        const std::span<const byte> payloadBytes)
{
    return FromWorldStreamBody{packetId, clientSessionId, playerId,
                               std::vector<byte>(payloadBytes.begin(), payloadBytes.end()),
                               std::chrono::steady_clock::now()};
}

void ZoneNetworkProcessor::PushToBasic(const PacketId packetId, const Core::SessionId clientSessionId,
                                       const Common::PlayerId playerId,
                                       const std::span<const byte> payloadBytes) const
{
    const auto target = Ids().ZoneTarget(_zoneId);

    Core::PushMsg<Core::EProducerType::Basic>(
        EZoneMsg::FromWorldStream, target.basic, Core::OwnerId{playerId.Value()},
        MakeBasicBody(packetId, clientSessionId, playerId, payloadBytes));
}

void ZoneNetworkProcessor::ReplyEcho(const Core::SessionId clientSessionId,
                                     const std::span<const byte> innerPayloadBytes) const
{
    const auto worldSession = _worldLink.Get();
    if (!worldSession)
    {
        return;
    }

    Common::C2ZEcho request;
    if (!Common::TryFromBytes(request, innerPayloadBytes))
    {
        // 형식이 깨진 요청은 다른 패킷처럼 답하지 않는다
        return;
    }

    Common::Z2CEcho reply;
    reply.data = std::move(request.data);

    Common::SendRelay(worldSession, PacketId::Z2WRelay, clientSessionId, reply);
}
