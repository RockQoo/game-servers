#pragma once

#include "Server/Core/Src/Pipeline/MessageProducer.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace Core
{
    // 이 프로세스의 레인 전부를 배열로 들고 있을 뿐인 자리.
    //
    // **전역이다.** 아래 PushMsg가 객체 없이 한 줄로 끝나게 하려는 것이고, 대가는 "전역
    // 상태에 의존한다"가 시그니처에 안 드러난다는 점이다. 그래서 수명 규약을 여기 박아둔다:
    //
    //   **Shutdown()을 main이 끝나기 전에 반드시 부른다.** 레인이 스레드를 소유하므로, 정적 소멸 순서에 맡기면 이미 죽은 객체를 가리키는 콜백이 남는다.
    //   App의 종료 경로에서 Stop() -> Shutdown() 순으로 부르는 것이 규약이다.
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

        // laneCount = 레인 개수 = 그 레인이 띄우는 스레드 개수.
        //
        // **useHash 를 끄는 레인은 예외적이다.** 주인이 0부터 촘촘한 서수라서 나머지 연산이
        // 1:1을 보장하는 경우에만 끈다(존 서버의 TICK 레인이 그렇다 -- "N번 존의 틱은 반드시
        // N번 스레드"를 보장해야 박자가 흔들리지 않는다). 나머지는 전부 켠 채로 둔다.
        void InitProducer(const EProducerType producerType, const int32_t laneCount, const bool useHash = true)
        {
            _producers[static_cast<size_t>(producerType)] =
                std::make_unique<MessageProducer>(producerType, laneCount, useHash);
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

        // **EProducerType 선언 순서(= 흐름 순서)대로 내린다.** 앞 단계가 먼저 끊겨야 뒤
        // 단계로 새 일이 안 들어오고, 뒤 단계가 밀린 것을 마저 처리한다.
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

        // 지금 각 레인에 밀려 있는 양을 로그로 남긴다. **부하에서 제일 먼저 볼 값이다** --
        // 처리량 수치만 보면 "느리다"까지만 알 수 있고 어디가 목인지는 안 보인다.
        //
        // 비어 있는 레인은 건너뛴다. 레인이 수십 개라 0만 줄줄이 찍으면 정작 밀린 줄이 묻힌다.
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

                // **배정 분포를 먼저 찍는다.** 밀린 게 없어도 찍는다 -- "노는 레인이 있는가"는
                // 막히기 전에 봐야 하는 값이고, 막히고 나서 보면 이미 늦다.
                //
                // 한 줄에 몰아 적는 이유: 레인이 8개면 줄이 8개가 되고, 프로듀서가 다섯이면
                // 40줄이 10초마다 쌓인다. 한 줄이면 눈으로 훑어도 치우침이 보인다.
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

                // 지연 분포(µs). p99 가 p50 보다 크게 튀면 가끔 오래 걸리는 메시지가 있다는 뜻이고,
                // 큐 대기만 커지면 일이 몰린 것, 처리까지 커지면 일 하나가 느려진 것이다.
                const auto wait = producer->TakeQueueWait();
                const auto handle = producer->TakeHandle();
                if (handle.count > 0)
                {
                    constexpr auto toUs = [](const int64_t ns) { return ns / 1000; };
                    LOG.Info(ELogCategory::General, "레인 지연(us)")
                        .KV("Producer", ToString(producer->GetProducerType()))
                        .KV("Count", handle.count)
                        .KV("WaitP50", toUs(wait.p50)).KV("WaitP99", toUs(wait.p99)).KV("WaitMax", toUs(wait.max))
                        .KV("HandleP50", toUs(handle.p50)).KV("HandleP99", toUs(handle.p99))
                        .KV("HandleMax", toUs(handle.max));
                }

                if (total == 0)
                {
                    continue;
                }

                // **Peak 과 Total 을 같이 본다.** 둘이 비슷하면 한 레인만 뜨거운 것이고
                // (주인 분포가 치우쳤다는 뜻), 고르게 퍼져 있으면 레인 수가 모자란 것이다.
                LOG.Info(ELogCategory::General, "레인 적체")
                    .KV("Producer", ToString(producer->GetProducerType()))
                    .KV("Lanes", laneCount)
                    .KV("Total", total)
                    .KV("Peak", peak)
                    .KV("PeakLane", peakLane);
            }
        }

        // 부하 측정용 지표 한 벌(intervals.perf_ms, 기본 꺼짐). 프로듀서마다 한 줄, 빈 레인도 찍는다 -- 시간 축 그래프는
        // 0 도 값이라 빠지면 선이 끊긴다. elapsed 는 앞 호출 뒤로 실제 흐른 시간(바쁜 비율의 분모)이다 -- 설정 주기를 분모로 쓰면
        // 지표 스레드가 늦게 깬 회차·첫 회차에서 비율이 틀린다(12-07 리뷰 C1-06). busyNs 는 핸들러가 끝날 때 통째로 더하므로 구간 경계를
        // 걸친 긴 핸들러(DB 레인 SP 등)는 끝난 구간에 몰려 BusyPct 가 100 을 넘을 수 있다(그 핸들러 몫이다).
        //
        // **LogStats 와 같은 히스토그램을 비우며 읽는다**(TakeQueueWait·TakeHandle). 둘을 같이 돌리면 서로 구간을 빼앗으므로
        // 앱이 지표를 켜면 10초 통계 타이머를 띄우지 않는다.
        //
        //   Pending/PendingMax  지금 큐에 남은 수(전체/가장 긴 레인)   Count  이 구간에 처리한 메시지 수
        //   Wait*Us             큐에서 기다린 시간(평균·p99·최대)     Handle*Us  핸들러 한 번(평균·p99·최대)
        //   BusyPct/BusyMaxPct  레인 평균/가장 바쁜 레인의 바쁜 비율(100 = 그 스레드가 쉬지 않았다), BusyMaxLane 그 레인 번호
        //   Wakes               잠들었다 깨어난 횟수(모든 레인 합)    EmptyWakes  깨어났는데 일이 없던 횟수
        //   SingleWakes         깨어나 메시지 하나만 처리하고 다시 잠든 횟수   SingleWakePct  SingleWakes / Wakes(%)
        //   MsgPerWake          Count / Wakes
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
                constexpr auto toUs = [](const int64_t ns) { return ns / 1000; };
                const auto avgUs = [](const HistogramSnapshot& s) { return s.count > 0 ? s.sum / s.count / 1000 : 0; };
                const auto pct = [intervalNs](const int64_t ns) { return static_cast<double>(ns) * 100.0 / static_cast<double>(intervalNs); };

                LOG.Info(ELogCategory::Perf, "레인")
                    .KV("Producer", ToString(producer->GetProducerType()))
                    .KV("Lanes", laneCount)
                    .KV("Pending", pending).KV("PendingMax", pendingMax)
                    .KV("Count", handle.count)
                    .KV("WaitAvgUs", avgUs(wait)).KV("WaitP99Us", toUs(wait.p99)).KV("WaitMaxUs", toUs(wait.max))
                    .KV("HandleAvgUs", avgUs(handle)).KV("HandleP99Us", toUs(handle.p99)).KV("HandleMaxUs", toUs(handle.max))
                    .KV("BusyPct", std::format("{:.1f}", pct(busySum) / static_cast<double>(std::max<size_t>(laneCount, 1))))
                    .KV("BusyMaxPct", std::format("{:.1f}", pct(busyMax)))
                    .KV("BusyMaxLane", busyMaxLane)
                    .KV("Wakes", wakes).KV("EmptyWakes", emptyWakes).KV("SingleWakes", singleWakes)
                    .KV("SingleWakePct", std::format("{:.1f}", wakes > 0 ? static_cast<double>(singleWakes) * 100.0 / static_cast<double>(wakes) : 0.0))
                    .KV("MsgPerWake", std::format("{:.2f}", wakes > 0 ? static_cast<double>(handle.count) / static_cast<double>(wakes) : 0.0));
            }
        }

        // 레인 객체 자체를 버린다. **Stop() 뒤에 App 종료 경로에서 부른다.**
        void Shutdown()
        {
            for (auto& producer : _producers)
            {
                producer.reset();
            }
        }

    private:
        ProducerHolder() = default;

        std::array<std::unique_ptr<MessageProducer>, static_cast<size_t>(EProducerType::Max)> _producers{};
    };

    // ── 자유 함수 ─────────────────────────────────────────────────────────────
    //
    // Pipeline은 객체가 아니라 이름 구획이라 인스턴스가 필요 없다. 전역 상태는 시그니처가
    // 아니라 **함수 몸통 안**에 숨어 있다.
    template <EProducerType T_PRODUCER_TYPE>
    [[nodiscard]] inline MessageProducer* GetProducer()
    {
        return ProducerHolder::Instance().GetProducer(T_PRODUCER_TYPE);
    }

    // 메시지 하나를 보낸다. 세 좌표를 그대로 받는다:
    //   msgType           -> 어느 함수   targetProcessorId -> 어느 객체
    //   msgOwnerId        -> 어느 스레드
    template <EProducerType T_PRODUCER_TYPE, typename TMsgId, typename TBody>
    void PushMsg(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId,
                 TBody body)
    {
        MessageProducer* const producer = GetProducer<T_PRODUCER_TYPE>();
        if (producer == nullptr)
        {
            LOG.Warning(ELogCategory::General, "만들지 않은 레인으로 메시지를 보냈다")
                .KV("Producer", ToString(T_PRODUCER_TYPE));
            return;
        }

        CountAlloc(EAllocSite::LaneMessage, 2);   // 부하 지표(켰을 때만): 메시지 + 본문
        auto message = std::make_unique<Message>();
        message->msgType = static_cast<uint32_t>(msgType);
        message->targetProcessorId = targetProcessorId;
        message->msgOwnerId = msgOwnerId;
        message->body = std::make_shared<TBody>(std::move(body));

        producer->PushMsg(std::move(message));
    }

    // 이미 만들어진 본문을 **복사 없이** 다시 넣는다. 받은 메시지를 주인만 바꿔 다른 레인으로
    // 넘기는 2단 수신이 쓴다. 본문은 받는 쪽에서 const 로만 읽으므로 공유해도 안전하다.
    template <EProducerType T_PRODUCER_TYPE, typename TMsgId, typename TBody>
    void PushMsg(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId,
                 std::shared_ptr<const TBody> body)
    {
        MessageProducer* const producer = GetProducer<T_PRODUCER_TYPE>();
        if (producer == nullptr)
        {
            LOG.Warning(ELogCategory::General, "만들지 않은 레인으로 메시지를 보냈다")
                .KV("Producer", ToString(T_PRODUCER_TYPE));
            return;
        }

        CountAlloc(EAllocSite::LaneMessage);   // 본문은 공유하므로 메시지 하나만
        auto message = std::make_unique<Message>();
        message->msgType = static_cast<uint32_t>(msgType);
        message->targetProcessorId = targetProcessorId;
        message->msgOwnerId = msgOwnerId;
        message->body = std::const_pointer_cast<TBody>(std::move(body));

        producer->PushMsg(std::move(message));
    }

    // body가 없는 메시지. 주인만으로 뜻이 서는 통지(연결 종료 등)가 여기 해당한다.
    template <EProducerType T_PRODUCER_TYPE, typename TMsgId>
    void PushMsg(const TMsgId msgType, const ProcessorId targetProcessorId, const OwnerId msgOwnerId)
    {
        MessageProducer* const producer = GetProducer<T_PRODUCER_TYPE>();
        if (producer == nullptr)
        {
            LOG.Warning(ELogCategory::General, "만들지 않은 레인으로 메시지를 보냈다")
                .KV("Producer", ToString(T_PRODUCER_TYPE));
            return;
        }

        CountAlloc(EAllocSite::LaneMessage);
        auto message = std::make_unique<Message>();
        message->msgType = static_cast<uint32_t>(msgType);
        message->targetProcessorId = targetProcessorId;
        message->msgOwnerId = msgOwnerId;

        producer->PushMsg(std::move(message));
    }
}
