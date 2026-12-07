#include <gtest/gtest.h>

#include "Server/Core/Src/Base/CoreException.h"
#include "Server/Core/Src/Pipeline/MessageProducer.h"
#include "Server/Core/Src/Pipeline/ProducerHolder.h"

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

namespace
{
    // 레인 지표 켜짐 표시는 프로세스 전역이다. 레인 시작 전에 켜고 테스트가 끝나면 끈다(레인은 시작할 때 한 번 읽는다).
    struct LaneActivityGuard
    {
        LaneActivityGuard() noexcept { Core::LaneSet::SetActivityEnabled(true); }
        ~LaneActivityGuard() { Core::LaneSet::SetActivityEnabled(false); }

        LaneActivityGuard(const LaneActivityGuard&) = delete;
        LaneActivityGuard& operator=(const LaneActivityGuard&) = delete;
        LaneActivityGuard(LaneActivityGuard&&) = delete;
        LaneActivityGuard& operator=(LaneActivityGuard&&) = delete;
    };

    // 부하 지표 TakeActivity: 잠들었다 깨어난 횟수, 메시지 하나만 처리하고 다시 잠든 횟수, 바쁜 시간.
    TEST(MessageProducerTest, LaneActivityCountsWakesSingleWakesAndBusyTime)
    {
        const LaneActivityGuard enabled;
        MessageProducer producer(EProducerType::Basic, 2, false);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();

        // 레인이 잠들 때까지 기다린 뒤 하나씩 넣는다 -- 넣을 때마다 깨어나 하나 처리하고 다시 잔다.
        std::this_thread::sleep_for(20ms);
        constexpr int32_t kSingles = 3;
        for (int32_t i = 0; i < kSingles; ++i)
        {
            Push(producer, target, ETestMsg::Slow, 0);
            ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == i + 1; }));
            std::this_thread::sleep_for(20ms);   // 다시 잠들 시간
        }

        const auto activity = producer.TakeActivity(0);
        EXPECT_EQ(activity.wakes, static_cast<uint64_t>(kSingles));
        EXPECT_EQ(activity.singleWakes, static_cast<uint64_t>(kSingles));
        EXPECT_EQ(activity.emptyWakes, 0u);
        EXPECT_GE(activity.busyNs, std::chrono::nanoseconds{2ms * kSingles}.count()) << "핸들러가 2ms 씩 잔다";

        // 일이 없던 레인 1 은 0 이고, 읽은 레인 0 은 비워진다.
        const auto idle = producer.TakeActivity(1);
        EXPECT_EQ(idle.wakes, 0u);
        EXPECT_EQ(idle.busyNs, 0);
        EXPECT_EQ(producer.TakeActivity(0).wakes, 0u);
        producer.Stop();
    }

    TEST(MessageProducerTest, LaneActivityBatchIsOneWakeNotSingle)
    {
        const LaneActivityGuard enabled;
        MessageProducer producer(EProducerType::Basic, 1, false);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();
        std::this_thread::sleep_for(20ms);

        // 처음 것이 2ms 자는 동안 나머지가 쌓인다 -- 한 번 깨어나 여러 개를 처리한다.
        constexpr int32_t kBatch = 5;
        for (int32_t i = 0; i < kBatch; ++i)
        {
            Push(producer, target, ETestMsg::Slow, 0);
        }
        ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == kBatch; }));
        std::this_thread::sleep_for(20ms);

        const auto activity = producer.TakeActivity(0);
        EXPECT_GE(activity.wakes, 1u);
        EXPECT_LT(activity.wakes, static_cast<uint64_t>(kBatch));
        EXPECT_EQ(activity.singleWakes, 0u) << "깨어나 하나만 하고 잔 적이 없다(최소 하나는 여러 개를 처리)";
        producer.Stop();
    }
}

namespace
{
    // 12-07 리뷰 C1-03 재현: 지표가 꺼져 있으면(기본) 레인 바쁜 시간·깨어남을 세지 않는다(수정 전에는 busyNs 약 1500만, wakes 1).
    TEST(MessageProducerTest, LaneActivityIsNotCountedWhileMetricsAreOff)
    {
        MessageProducer producer(EProducerType::Basic, 1, false);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        const auto target = producer.AddProcessor(std::move(processor));
        producer.Start();
        std::this_thread::sleep_for(20ms);

        Push(producer, target, ETestMsg::Slow, 0);
        ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == 1; }));
        std::this_thread::sleep_for(20ms);

        const auto activity = producer.TakeActivity(0);
        EXPECT_EQ(activity.busyNs, 0);
        EXPECT_EQ(activity.wakes, 0u);
        producer.Stop();
    }
}

// 12-07 3차 리뷰 C1-06: [Perf] 레인 줄은 하나만 처리하고 다시 잠든 횟수(SingleWakes)와 그 비율(SingleWakePct = SingleWakes / Wakes)을 같이 찍는다.
namespace
{
    // "Key : 값" 의 값. 없으면 빈 문자열.
    [[nodiscard]] std::string LaneField(const std::string& line, const std::string& key)
    {
        const auto marker = key + " : ";
        const auto at = line.find(marker);
        if (at == std::string::npos)
        {
            return {};
        }
        const auto begin = at + marker.size();
        const auto end = line.find_first_of(",\r\n", begin);
        return line.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    }

    TEST(ProducerHolderPerfTest, LanePerfLineHasSingleWakeRatio)
    {
        const LaneActivityGuard enabled;
        auto& holder = Core::ProducerHolder::Instance();
        holder.InitProducer(EProducerType::Basic, 1, false);
        auto processor = std::make_unique<RecordingProcessor>();
        auto* const recorder = processor.get();
        auto* const producer = holder.GetProducer(EProducerType::Basic);
        const auto target = producer->AddProcessor(std::move(processor));
        holder.Start();

        // 하나씩 넣어 깨어날 때마다 하나만 처리하게 한다(LaneActivityCountsWakesSingleWakesAndBusyTime 과 같은 방식).
        std::this_thread::sleep_for(20ms);
        constexpr int32_t kSingles = 2;
        for (int32_t i = 0; i < kSingles; ++i)
        {
            Push(*producer, target, ETestMsg::Slow, 0);
            ASSERT_TRUE(WaitUntil([&] { return recorder->handled.load() == i + 1; }));
            std::this_thread::sleep_for(20ms);
        }

        Core::Logger::Instance().Initialize({}, Core::ELogLevel::Info);
        testing::internal::CaptureStdout();
        holder.LogPerf(1s);
        const auto output = testing::internal::GetCapturedStdout();
        Core::Logger::Instance().Initialize({}, Core::ELogLevel::Warning);
        holder.Stop();
        holder.Shutdown();

        EXPECT_EQ(LaneField(output, "Wakes"), std::to_string(kSingles)) << output;
        EXPECT_EQ(LaneField(output, "SingleWakes"), std::to_string(kSingles)) << output;
        EXPECT_EQ(LaneField(output, "SingleWakePct"), "100.0") << output;
    }
}
