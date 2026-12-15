#pragma once

#include "Server/Core/Src/Pipeline/MessageProducer.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace Core
{
    // 전역이다(PushMsg 가 객체 없이 한 줄로 끝나게). 전제: main 이 끝나기 전에 Stop() -> Shutdown() 을 부른다 --
    // 레인이 스레드를 소유해 정적 소멸 순서에 맡기면 이미 죽은 객체를 가리키는 콜백이 남는다.
    class ProducerHolder final
    {
    public:
        [[nodiscard]] static ProducerHolder& Instance()
        {
            static ProducerHolder s_instance;
            return s_instance;
        }

        ProducerHolder(const ProducerHolder&) = delete;
        ProducerHolder& operator=(const ProducerHolder&) = delete;

        // shouldUseHash 는 주인이 0부터 촘촘한 서수라 나머지 연산이 1:1일 때만 끈다
        // (존 TICK: N번 존의 틱이 반드시 N번 스레드여야 박자가 흔들리지 않는다).
        void InitProducer(const EProducerType producerType, const int32_t laneCount, const bool shouldUseHash = true)
        {
            _producers[static_cast<size_t>(producerType)] =
                std::make_unique<MessageProducer>(producerType, laneCount, shouldUseHash);
        }

        [[nodiscard]] MessageProducer* GetProducer(const EProducerType producerType) const noexcept
        {
            return _producers[static_cast<size_t>(producerType)].get();
        }

        void Start()
        {
            for (const auto& producer : _producers)
            {
                if (producer)
                {
                    producer->Start();
                }
            }
        }

        // EProducerType 선언 순서(= 흐름 순서)대로 내린다: 앞 단계가 먼저 끊겨야 뒤 단계로 새 일이
        // 안 들어오고, 뒤 단계가 밀린 것을 마저 처리한다.
        void Stop()
        {
            for (const auto& producer : _producers)
            {
                if (producer)
                {
                    producer->Stop();
                }
            }
        }

        // 적체는 빈 레인을 건너뛴다(0이 줄줄이 찍히면 밀린 줄이 묻힌다).
        void LogStats() const
        {
            for (const auto& producer : _producers)
            {
                if (!producer)
                {
                    continue;
                }

                const auto laneCount = static_cast<size_t>(producer->LaneCount());

                size_t total = 0;
                size_t peak = 0;
                size_t peakLane = 0;
                for (size_t laneIndex = 0; laneIndex < laneCount; ++laneIndex)
                {
                    const auto pending = producer->PendingCount(laneIndex);
                    total += pending;
                    if (pending > peak)
                    {
                        peak = pending;
                        peakLane = laneIndex;
                    }
                }

                // 분포는 밀린 게 없어도 찍는다(노는 레인은 막히기 전에 봐야 한다). 한 줄에 몰아 치우침이 한눈에 보이게.
                uint64_t pushTotal = 0;
                std::string distribution;
                for (size_t laneIndex = 0; laneIndex < laneCount; ++laneIndex)
                {
                    const auto pushed = producer->PushCount(laneIndex);
                    pushTotal += pushed;

                    if (!distribution.empty())
                    {
                        distribution += ",";
                    }
                    distribution += std::to_string(pushed);
                }

                if (pushTotal > 0)
                {
                    LOG.Info(ELogCategory::General, "레인 분포")
                        .KV("Producer", ToString(producer->GetProducerType()))
                        .KV("Lanes", laneCount)
                        .KV("Pushed", pushTotal)
                        .KV("PerLane", distribution);
                }

                const auto wait = producer->TakeQueueWait();
                const auto handle = producer->TakeHandle();
                if (handle.count > 0)
                {
                    constexpr auto kToUs = [](const int64_t ns) { return ns / kNsPerUs; };
                    LOG.Info(ELogCategory::General, "레인 지연(us)")
                        .KV("Producer", ToString(producer->GetProducerType()))
                        .KV("Count", handle.count)
                        .KV("WaitP50", kToUs(wait.p50)).KV("WaitP99", kToUs(wait.p99)).KV("WaitMax", kToUs(wait.max))
                        .KV("HandleP50", kToUs(handle.p50)).KV("HandleP99", kToUs(handle.p99))
                        .KV("HandleMax", kToUs(handle.max));
                }

                if (total == 0)
                {
                    continue;
                }

                LOG.Info(ELogCategory::General, "레인 적체")
                    .KV("Producer", ToString(producer->GetProducerType()))
                    .KV("Lanes", laneCount)
                    .KV("Total", total)
                    .KV("Peak", peak)
                    .KV("PeakLane", peakLane);
            }
        }

        // 빈 레인도 찍는다(그래프에서 0 이 빠지면 선이 끊긴다). 분모는 실제 경과 elapsed: 설정 주기로 나누면 늦게 깬·첫 회차 비율이 틀린다.
        // busyNs 는 핸들러가 끝날 때 통째로 더해 구간을 걸친 긴 핸들러(DB SP 등)는 BusyPct 가 100 을 넘을 수 있다.
        // 함정: LogStats 와 같은 히스토그램을 비우며 읽는다 -- 같이 돌리면 구간을 빼앗는다. 자세히: Docs/perf-metrics.html
        void LogPerf(const std::chrono::nanoseconds elapsed) const
        {
            const auto intervalNs = std::max<int64_t>(elapsed.count(), 1);
            for (const auto& producer : _producers)
            {
                if (!producer)
                {
                    continue;
                }

                const auto laneCount = static_cast<size_t>(producer->LaneCount());
                size_t pending = 0;
                size_t pendingMax = 0;
                int64_t busySum = 0;
                int64_t busyMax = 0;
                size_t busyMaxLane = 0;
                uint64_t wakes = 0;
                uint64_t emptyWakes = 0;
                uint64_t singleWakes = 0;
                for (size_t laneIndex = 0; laneIndex < laneCount; ++laneIndex)
                {
                    const auto lanePending = producer->PendingCount(laneIndex);
                    pending += lanePending;
                    pendingMax = std::max(pendingMax, lanePending);

                    const auto activity = producer->TakeActivity(laneIndex);
                    busySum += activity.busyNs;
                    if (activity.busyNs > busyMax)
                    {
                        busyMax = activity.busyNs;
                        busyMaxLane = laneIndex;
                    }
                    wakes += activity.wakes;
                    emptyWakes += activity.emptyWakes;
                    singleWakes += activity.singleWakes;
                }

                const auto wait = producer->TakeQueueWait();
                const auto handle = producer->TakeHandle();
                constexpr auto kToUs = [](const int64_t ns) { return ns / kNsPerUs; };
                const auto avgUs = [](const HistogramSnapshot& s)
                { return s.count > 0 ? s.sum / s.count / kNsPerUs : 0; };
                const auto pct = [intervalNs](const int64_t ns)
                {
                    return static_cast<double>(ns) * kPercent / static_cast<double>(intervalNs);
                };

                LOG.Info(ELogCategory::Perf, "레인")
                    .KV("Producer", ToString(producer->GetProducerType()))
                    .KV("Lanes", laneCount)
                    .KV("Pending", pending).KV("PendingMax", pendingMax)
                    .KV("Count", handle.count)
                    .KV("WaitAvgUs", avgUs(wait))
                    .KV("WaitP99Us", kToUs(wait.p99))
                    .KV("WaitMaxUs", kToUs(wait.max))
                    .KV("HandleAvgUs", avgUs(handle))
                    .KV("HandleP99Us", kToUs(handle.p99))
                    .KV("HandleMaxUs", kToUs(handle.max))
                    .KV("BusyPct",
                        std::format("{:.1f}", pct(busySum) / static_cast<double>(std::max<size_t>(laneCount, 1))))
                    .KV("BusyMaxPct", std::format("{:.1f}", pct(busyMax)))
                    .KV("BusyMaxLane", busyMaxLane)
                    .KV("Wakes", wakes)
                    .KV("EmptyWakes", emptyWakes)
                    .KV("SingleWakes", singleWakes)
                    .KV("SingleWakePct",
                        std::format("{:.1f}",
                                    wakes > 0 ? static_cast<double>(singleWakes) * kPercent / static_cast<double>(wakes)
                                              : 0.0))
                    .KV("MsgPerWake",
                        std::format("{:.2f}",
                                    wakes > 0 ? static_cast<double>(handle.count) / static_cast<double>(wakes) : 0.0));
            }
        }

        // 전제: Stop() 뒤에 부른다.
        void Shutdown()
        {
            for (auto& producer : _producers)
            {
                producer.reset();
            }
        }

    private:
        static constexpr int32_t kNsPerUs = 1000;
        static constexpr double kPercent = 100.0;

        ProducerHolder() = default;

        std::array<MessageProducer::UPtr,static_cast<size_t>(EProducerType::Max)> _producers{};
    };

    template <EProducerType kProducerType>
    [[nodiscard]] inline MessageProducer* GetProducer()
    {
        return ProducerHolder::Instance().GetProducer(kProducerType);
    }

    namespace Detail
    {
        // 레인이 없으면 본문을 만들기 전에 버린다. fillBody 가 본문을 채운다(본문 없는 메시지는 아무것도 안 한다).
        template <EProducerType kProducerType, typename TMsgId, typename TFillBody>
        void PushMessage(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId,
                         const uint64_t allocCount, const TFillBody& fillBody)
        {
            MessageProducer* const producer = GetProducer<kProducerType>();
            if (producer == nullptr)
            {
                LOG.Warning(ELogCategory::General, "만들지 않은 레인으로 메시지를 보냈다")
                    .KV("Producer", ToString(kProducerType));
                return;
            }

            // 부하 지표(켰을 때만)
            CountAlloc(EAllocSite::LaneMessage, allocCount);
            auto message = std::make_unique<Message>();
            message->msgType = static_cast<uint32_t>(msgType);
            message->targetProcessorId = targetProcessorId;
            message->msgOwnerId = msgOwnerId;
            fillBody(*message);

            producer->PushMsg(std::move(message));
        }
    }

    // msgType = 어느 함수, targetProcessorId = 어느 객체, msgOwnerId = 어느 레인(스레드).
    template <EProducerType kProducerType, typename TMsgId, typename TBody>
    void PushMsg(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId,
                 TBody body)
    {
        // 메시지 + 본문
        Detail::PushMessage<kProducerType>(msgType, targetProcessorId, msgOwnerId, 2,
            [&body](Message& message) { message.body = std::make_shared<TBody>(std::move(body)); });
    }

    // 2단 수신이 본문을 복사 없이 다른 레인으로 넘긴다. 받는 쪽이 const 로만 읽으므로 공유해도 안전하다.
    template <EProducerType kProducerType, typename TMsgId, typename TBody>
    void PushMsg(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId,
                 std::shared_ptr<const TBody> body)
    {
        // 본문은 공유하므로 메시지 하나만
        Detail::PushMessage<kProducerType>(msgType, targetProcessorId, msgOwnerId, 1,
            [&body](Message& message) { message.body = std::const_pointer_cast<TBody>(std::move(body)); });
    }

    template <EProducerType kProducerType, typename TMsgId>
    void PushMsg(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId)
    {
        Detail::PushMessage<kProducerType>(msgType, targetProcessorId, msgOwnerId, 1, [](Message& /*message*/) {});
    }
}
