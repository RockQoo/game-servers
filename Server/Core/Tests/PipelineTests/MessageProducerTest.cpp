#include <gtest/gtest.h>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Pipeline/MessageProducer.h"

namespace
{
    using namespace std::chrono_literals;
    using Core::EProducerType;
    using Core::Message;
    using Core::MessageProcessor;
    using Core::MessageProducer;
    using Core::OwnerId;
    using Core::ProcessorId;

    enum class ETestMsg : uint32_t
    {
        Record = 1,
        Throw = 2,
        Slow = 3,
        Unregistered = 99,
    };

    struct RecordBody
    {
        int64_t owner{};
        int32_t sequence{};
    };

    // 받은 메시지를 (스레드, 주인, 순번)으로 적어 둔다.
    class RecordingProcessor final : public MessageProcessor
    {
    public:
        struct Entry
        {
            std::thread::id thread;
            int64_t owner{};
            int32_t sequence{};
        };

        [[nodiscard]] std::string_view Name() const override { return "Recording"; }

        void RegistHandler() override
        {
            Regist(ETestMsg::Record, &RecordingProcessor::OnRecord);
            Regist(ETestMsg::Throw, &RecordingProcessor::OnThrow);
            Regist(ETestMsg::Slow, &RecordingProcessor::OnSlow);
        }

        [[nodiscard]] std::vector<Entry> Entries() const
        {
            const std::lock_guard lock(_mutex);
            return _entries;
        }

        std::atomic<int32_t> handled{0};

    private:
        void OnRecord(const OwnerId& owner, const RecordBody& body)
        {
            {
                const std::lock_guard lock(_mutex);
                _entries.push_back({std::this_thread::get_id(), owner.value, body.sequence});
            }
            handled.fetch_add(1);
        }

        void OnThrow(const OwnerId&) { throw std::runtime_error("handler failed"); }

        void OnSlow(const OwnerId&)
        {
            std::this_thread::sleep_for(2ms);
            handled.fetch_add(1);
        }

        mutable std::mutex _mutex;
        std::vector<Entry> _entries;
    };

    void Push(const MessageProducer& producer, const ProcessorId target, const ETestMsg type, const int64_t owner,
              const int32_t sequence = 0)
    {
        auto message = std::make_unique<Message>();
        message->msgType = static_cast<uint32_t>(type);
        message->targetProcessorId = target;
        message->msgOwnerId = OwnerId{owner};
        message->body = std::make_shared<RecordBody>(RecordBody{owner, sequence});
        producer.PushMsg(std::move(message));
    }

    template <typename F>
    bool WaitUntil(F&& condition, const std::chrono::milliseconds timeout = 5s)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition())
        {
            if (std::chrono::steady_clock::now() > deadline)
            {
                return false;
            }
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    TEST(LaneIndexOfTest, WithoutHashOrdinalsMapOneToOne)
    {
        for (int64_t ordinal = 0; ordinal < 8; ++ordinal)
        {
            EXPECT_EQ(Core::LaneIndexOf(OwnerId{ordinal}, 8, false), static_cast<size_t>(ordinal));
        }
        EXPECT_EQ(Core::LaneIndexOf(OwnerId{9}, 8, false), 1u);
    }

    TEST(LaneIndexOfTest, SameOwnerAlwaysSameLane)
    {
        for (int64_t owner = 1000; owner < 1100; ++owner)
        {
            const auto lane = Core::LaneIndexOf(OwnerId{owner}, 4, true);
            EXPECT_LT(lane, 4u);
            EXPECT_EQ(lane, Core::LaneIndexOf(OwnerId{owner}, 4, true));
        }
    }

    TEST(MessageProducerTest, ZeroLanesThrows)
    {
        EXPECT_THROW(MessageProducer(EProducerType::Basic, 0, true), Core::CoreException);
    }

    // 핵심 계약: 같은 주인의 메시지는 언제나 같은 스레드에서, 넣은 순서대로 처리된다(그래서 주인 데이터에 락이 없다).
    TEST(MessageProducerTest, SameOwnerRunsOnOneThreadInOrder)
    {
        MessageProducer producer(EProducerType::Basic, 4, true);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();

        constexpr int32_t kOwners = 16;
        constexpr int32_t kPerOwner = 500;
        // 생산자도 여럿: 주인 하나는 생산자 하나가 넣는다(넣는 순서가 정해져야 처리 순서를 볼 수 있다)
        {
            std::vector<std::jthread> producers;
            for (int32_t p = 0; p < 4; ++p)
            {
                producers.emplace_back([&, p] {
                    for (int32_t seq = 0; seq < kPerOwner; ++seq)
                    {
                        for (int64_t owner = p; owner < kOwners; owner += 4)
                        {
                            Push(producer, target, ETestMsg::Record, owner, seq);
                        }
                    }
                });
            }
        }
        ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == kOwners * kPerOwner; }));
        producer.Stop();

        std::unordered_map<int64_t, std::vector<RecordingProcessor::Entry>> byOwner;
        std::unordered_set<std::thread::id> threads;
        for (const auto& entry : recorder->Entries())
        {
            byOwner[entry.owner].push_back(entry);
            threads.insert(entry.thread);
        }
        ASSERT_EQ(byOwner.size(), size_t{kOwners});
        for (const auto& [owner, entries] : byOwner)
        {
            ASSERT_EQ(entries.size(), size_t{kPerOwner});
            for (int32_t i = 0; i < kPerOwner; ++i)
            {
                ASSERT_EQ(entries[static_cast<size_t>(i)].sequence, i) << "owner=" << owner;
                ASSERT_EQ(entries[static_cast<size_t>(i)].thread, entries[0].thread) << "owner=" << owner;
            }
        }
        EXPECT_GT(threads.size(), 1u) << "주인이 여럿이면 레인 여러 개에 나뉘어야 한다";
        EXPECT_LE(threads.size(), 4u);
    }

    TEST(MessageProducerTest, InvalidProcessorIsDroppedAndUnknownMsgTypeIgnored)
    {
        MessageProducer producer(EProducerType::Basic, 1, true);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();

        Push(producer, ProcessorId{}, ETestMsg::Record, 1);       // 무효 id
        Push(producer, ProcessorId{5}, ETestMsg::Record, 1);      // 없는 프로세서
        Push(producer, target, ETestMsg::Unregistered, 1);        // 등록 안 된 메시지
        Push(producer, target, ETestMsg::Record, 1, 42);          // 정상
        ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == 1; }));
        producer.Stop();

        const auto entries = recorder->Entries();
        ASSERT_EQ(entries.size(), 1u);
        EXPECT_EQ(entries[0].sequence, 42);
    }

    // 핸들러가 던져도 그 메시지만 버리고 레인은 계속 돈다(레인 스레드가 죽으면 그 레인의 주인 전원이 멈춘다).
    TEST(MessageProducerTest, HandlerExceptionDoesNotKillLane)
    {
        MessageProducer producer(EProducerType::Basic, 1, true);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();

        Push(producer, target, ETestMsg::Throw, 1);
        Push(producer, target, ETestMsg::Record, 1, 7);
        ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == 1; }));
        producer.Stop();
    }

    // Stop 은 큐에 남은 메시지를 다 처리한 뒤 돌아온다(상한 3초 안에서). 종료 때 DB 쓰기를 잃지 않는 근거.
    TEST(MessageProducerTest, StopDrainsQueuedMessages)
    {
        MessageProducer producer(EProducerType::Db, 2, true);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();

        constexpr int32_t kCount = 200;  // 2ms × 100(레인당) = 약 200ms 분량
        for (int32_t i = 0; i < kCount; ++i)
        {
            Push(producer, target, ETestMsg::Slow, i);
        }
        producer.Stop();
        EXPECT_EQ(recorder->handled.load(), kCount);
    }

    TEST(MessageProducerTest, CountsAndLatencyAreRecorded)
    {
        MessageProducer producer(EProducerType::Basic, 2, false);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();

        for (int32_t i = 0; i < 10; ++i)
        {
            Push(producer, target, ETestMsg::Slow, 0);  // 해시를 끄면 주인 0 은 레인 0
        }
        ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == 10; }));
        producer.Stop();

        EXPECT_EQ(producer.PushCount(0), 10u);
        EXPECT_EQ(producer.PushCount(1), 0u);
        EXPECT_EQ(producer.PendingCount(0), 0u);

        const auto handle = producer.TakeHandle();
        const auto wait = producer.TakeQueueWait();
        EXPECT_EQ(handle.count, 10);
        EXPECT_EQ(wait.count, 10);
        EXPECT_GE(handle.p50, std::chrono::nanoseconds{2ms}.count()) << "핸들러가 2ms 잔다";
        // 한 레인에 10개를 몰아 넣었으니 뒤에 넣은 것은 앞의 것들이 끝날 때까지 기다린다
        EXPECT_GE(wait.max, std::chrono::nanoseconds{10ms}.count());
        EXPECT_EQ(producer.TakeHandle().count, 0) << "읽으면 비운다";
    }
}
