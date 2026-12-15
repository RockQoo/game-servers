#pragma once

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Pipeline/MessageProcessor.h"
#include "Server/Core/Src/Pipeline/LaneSet.h"

namespace Core
{
    // 레인 묶음끼리 아무것도 공유하지 않아 한 묶음이 밀려도 다른 묶음의 스레드를 뺏지 않는다.
    class MessageProducer final
    {
    public:
        using UPtr = std::unique_ptr<MessageProducer>;

        // 캐시 라인 하나를 통째로 차지한다: 붙여 놓으면 레인마다 세는 스레드들이 같은 줄을 뺏어(거짓 공유) 병목이 된다.
        // C4324 는 의도한 것이라 이 선언에서만 끈다(전역 /wd 로 끄면 진짜 실수를 놓친다).
#pragma warning(push)
#pragma warning(disable : 4324)
        struct alignas(std::hardware_destructive_interference_size) LaneCounter
        {
            std::atomic<uint64_t> value{0};
        };
#pragma warning(pop)

        // shouldUseHash: 자세히 LaneIndexOf 주석.
        MessageProducer(const EProducerType producerType, const int32_t laneCount, const bool shouldUseHash)
            : _producerType(producerType)
            , _laneCount(laneCount)
            , _shouldUseHash(shouldUseHash)
            , _lanes(std::make_unique<LaneSet>(static_cast<size_t>(laneCount > 0 ? laneCount : 1)))
            , _pushCounts(std::make_unique<std::vector<LaneCounter>>(
                  static_cast<size_t>(laneCount > 0 ? laneCount : 1)))
        {
            if (laneCount <= 0)
            {
                throw CoreException(ECoreErrorCode::InvalidArgument,
                                          "MessageProducer: laneCount는 0보다 커야 한다");
            }
        }

        ~MessageProducer() { Stop(); }

        MessageProducer(const MessageProducer&) = delete;
        MessageProducer& operator=(const MessageProducer&) = delete;

        ProcessorId AddProcessor(MessageProcessorBase::UPtr processor)
        {
            const ProcessorId processorId{static_cast<int32_t>(_processors.size())};
            processor->_processorId = processorId;
            processor->RegistHandler();
            _processors.push_back(std::move(processor));
            return processorId;
        }

        void Start() { _lanes->Start(std::string(ToString(_producerType))); }
        void Stop() { _lanes->Stop(); }

        void PushMsg(Message::UPtr message) const
        {
            const auto laneIndex = LaneIndexOf(message->msgOwnerId, _lanes->LaneCount(), _shouldUseHash);

            // 배정 분포용: 밀린 개수로는 노는 레인이 안 보인다(밀린 게 없으면 똑같이 0).
            (*_pushCounts)[laneIndex].value.fetch_add(1, std::memory_order_relaxed);

            // 큐에 넣기 전에 검사해야 잘못 보낸 것을 바로 드러낸다(넣은 뒤엔 못 알린다).
            if (!message->targetProcessorId.IsValid() ||
                _processors.size() <= static_cast<size_t>(message->targetProcessorId.value))
            {
                LOG.Warning(ELogCategory::General, "없는 프로세서로 메시지를 보냈다")
                    .KV("Producer", ToString(_producerType))
                    .KV("ProcessorId", message->targetProcessorId.value);
                return;
            }
            message->targetProcessor = _processors[static_cast<size_t>(message->targetProcessorId.value)].get();

            _lanes->Post(laneIndex, std::move(message));
        }

        [[nodiscard]] EProducerType GetProducerType() const noexcept { return _producerType; }
        [[nodiscard]] int32_t LaneCount() const noexcept { return _laneCount; }

        [[nodiscard]] size_t PendingCount(const size_t laneIndex) const noexcept
        {
            return _lanes->PendingCount(laneIndex);
        }

        // 읽은 구간을 비운다.
        [[nodiscard]] HistogramSnapshot TakeQueueWait() noexcept { return _lanes->TakeQueueWait(); }
        [[nodiscard]] HistogramSnapshot TakeHandle() noexcept { return _lanes->TakeHandle(); }
        [[nodiscard]] LaneSet::LaneActivity TakeActivity(const size_t laneIndex) noexcept
        {
            return _lanes->TakeActivity(laneIndex);
        }

        [[nodiscard]] uint64_t PushCount(const size_t laneIndex) const noexcept
        {
            return (*_pushCounts)[laneIndex].value.load(std::memory_order_relaxed);
        }

    private:
        const EProducerType _producerType{};
        const int32_t _laneCount{};
        const bool _shouldUseHash{true};

        std::vector<MessageProcessorBase::UPtr> _processors;

        // PushMsg(const) 안에서도 넣어야 하므로 포인터가 가리키는 쪽은 const 가 아니다.
        const LaneSet::UPtr _lanes;

        // _lanes 와 같은 이유로 포인터 뒤. relaxed 로 센다(통계라 순서 불필요, 동기화하면 재는 일이 대상을 느리게 한다).
        const std::unique_ptr<std::vector<LaneCounter>> _pushCounts;
    };
}
