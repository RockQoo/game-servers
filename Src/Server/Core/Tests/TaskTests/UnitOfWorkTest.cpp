#include <gtest/gtest.h>

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Task/UnitOfWork.h"

namespace
{
    using Core::ITask;
    using Core::Paired;
    using Core::UnitOfWork;

    // 콘텐츠 계층의 ETaskType 자리(밑 타입 uint16_t).
    enum class ETestTaskType : uint16_t
    {
        Gold = 7,
        Name = 8,
    };

    // 태스크 값은 SERIALIZE_FIELDS 구조체다(Core::TaskValue).
    struct GoldValue
    {
        int64_t amount{};

        SERIALIZE_FIELDS(amount)
    };

    struct NameValue
    {
        std::string name{};

        SERIALIZE_FIELDS(name)
    };

    using GoldTask = Core::PairedTask<GoldValue, ETestTaskType::Gold>;
    using NameTask = Core::PairedTask<NameValue, ETestTaskType::Name>;

    // PairedTask 가 아닌 태스크(예전 손 클래스 모양). AddTask 가 받지 않아야 한다.
    class HandTask final : public ITask
    {
    public:
        using ValueType = GoldValue;
        HandTask(GoldValue /*next*/, GoldValue /*prev*/) {}
        [[nodiscard]] uint16_t Kind() const noexcept override { return 9; }
        void Write(Core::ByteWriter& /*writer*/) const override {}
    };

    enum class ETestError : int32_t
    {
        None = 0,
        NotEnoughGold = 3,
        Full = 4,
    };

    // 테스트에서 보호 멤버(Tasks)를 들여다보려고 상속한다. 실제 서버도 이렇게 자기 UnitOfWork 를 만든다.
    class TestUnitOfWork final : public UnitOfWork
    {
    public:
        using UnitOfWork::UnitOfWork;
        using UnitOfWork::ClearTasks;
        using UnitOfWork::Tasks;
    };

    // ── 모양 강제(컴파일 시간) ── 값은 SERIALIZE_FIELDS 구조체만, AddTask 는 PairedTask 에 (next, prev) 두 값만.
    template <typename TTask, typename... TArgs>
    concept CanAddTask = requires(TestUnitOfWork& work, TArgs&&... args) { work.template AddTask<TTask>(std::forward<TArgs>(args)...); };

    static_assert(Core::TaskValue<GoldValue> && Core::TaskValue<NameValue>);
    static_assert(!Core::TaskValue<int64_t>, "맨 정수는 태스크 값이 아니다");
    static_assert(!Core::TaskValue<std::string>, "맨 문자열도 아니다");
    static_assert(std::is_same_v<GoldTask::ValueType, GoldValue>);
    static_assert(GoldTask::kTaskKind == 7);
    static_assert(Core::IsPairedTask<GoldTask> && !Core::IsPairedTask<HandTask>);
    static_assert(CanAddTask<GoldTask, GoldValue, GoldValue>);
    static_assert(!CanAddTask<GoldTask, GoldValue>, "Prev 를 빠뜨릴 수 없다");
    static_assert(!CanAddTask<GoldTask, GoldValue, GoldValue, int>, "세 번째 값을 받을 자리가 없다");
    static_assert(!CanAddTask<GoldTask, int64_t, int64_t>, "값 구조체가 아닌 것을 넣을 수 없다");
    static_assert(!CanAddTask<HandTask, GoldValue, GoldValue>, "PairedTask 가 아닌 태스크는 기록할 수 없다");

    TEST(PairedTest, KeepsNewAndPrevTogether)
    {
        const Paired<int64_t> value(150, 100);
        EXPECT_EQ(value.New(), 150);
        EXPECT_EQ(value.Prev(), 100);
    }

    // New 는 rvalue 짝에서만 꺼내 옮길 수 있다(재리뷰 C1-05 -- World MailCache::Apply 가 읽은 우편을 복사하지 않고 캐시로 옮긴다).
    template <typename TPaired>
    concept CanTakeNew = requires(TPaired&& paired) { std::forward<TPaired>(paired).TakeNew(); };
    static_assert(CanTakeNew<Paired<std::string>&&>);
    static_assert(!CanTakeNew<Paired<std::string>&>, "이름 있는 짝에서는 꺼낼 수 없다(std::move 가 드러나야 한다)");
    static_assert(!CanTakeNew<const Paired<std::string>&&>, "const 짝에서는 꺼낼 수 없다");

    TEST(PairedTest, TakeNewMovesWithoutCopy)
    {
        std::string text(1000, 'B');
        const auto* const buffer = text.data();
        Paired<std::string> value(std::move(text), std::string{});
        const auto taken = std::move(value).TakeNew();
        EXPECT_EQ(taken.size(), 1000u);
        EXPECT_EQ(taken.data(), buffer) << "같은 버퍼 = 복사하지 않고 옮겼다";
    }

    // 본문 = New 다음 Prev(같은 타입 두 개). 같은 타입 두 번으로 읽으면 그대로 나온다.
    TEST(PairedTaskTest, WritesNewThenPrev)
    {
        const NameTask task(NameValue{"new"}, NameValue{"old"});
        Core::ByteWriter writer;
        task.Write(writer);
        ASSERT_TRUE(writer.IsValid());
        const auto bytes = writer.TakeBuffer();
        EXPECT_EQ(bytes.size(), (2u + 3u) * 2u) << "문자열 길이(2) + 바이트, 두 번";

        Core::ByteReader reader(bytes);
        NameValue next;
        NameValue prev;
        reader >> next >> prev;
        ASSERT_TRUE(reader.IsValid());
        EXPECT_EQ(reader.ReadPos(), reader.Size()) << "남는 바이트가 없다";
        EXPECT_EQ(next.name, "new");
        EXPECT_EQ(prev.name, "old");
    }

    TEST(UnitOfWorkTest, StartsEmptyWithOwnerAndRequest)
    {
        const TestUnitOfWork work(42, 9001);
        EXPECT_TRUE(work.IsEmpty());
        EXPECT_FALSE(work.HasError());
        EXPECT_EQ(work.GetOwnerId(), 42u);
        EXPECT_EQ(work.GetRequestId(), 9001);
    }

    TEST(UnitOfWorkTest, AddTaskKeepsOrderAndArguments)
    {
        TestUnitOfWork work(1, 1);
        auto& gold = work.AddTask<GoldTask>(GoldValue{150}, GoldValue{100});
        work.AddTask<NameTask>(NameValue{"new"}, NameValue{"old"});

        EXPECT_FALSE(work.IsEmpty());
        ASSERT_EQ(work.Tasks().size(), 2u);
        EXPECT_EQ(&gold, work.Tasks()[0].get()) << "돌려준 참조가 목록 안의 그 태스크다";
        EXPECT_EQ(work.Tasks()[0]->Kind(), GoldTask::kTaskKind);
        EXPECT_EQ(gold.Value().New().amount, 150);
        EXPECT_EQ(gold.Value().Prev().amount, 100);
        const auto& name = static_cast<const NameTask&>(*work.Tasks()[1]);
        EXPECT_EQ(name.Value().New().name, "new");
        EXPECT_EQ(name.Value().Prev().name, "old");
    }

    // 첫 오류만 남는다: 실패 원인 하나를 클라이언트에 알리는데, 뒤따른 부수 오류가 원인을 덮으면 안 된다.
    TEST(UnitOfWorkTest, FirstErrorWins)
    {
        TestUnitOfWork work(1, 1);
        work.SetError(ETestError::NotEnoughGold);
        work.SetError(ETestError::Full);
        EXPECT_TRUE(work.HasError());
        EXPECT_EQ(work.GetError(), static_cast<int32_t>(ETestError::NotEnoughGold));
    }

    TEST(UnitOfWorkTest, ClearTasksEmpties)
    {
        TestUnitOfWork work(1, 1);
        work.AddTask<GoldTask>(GoldValue{1}, GoldValue{0});
        work.ClearTasks();
        EXPECT_TRUE(work.IsEmpty());
    }

    TEST(RollbackUnitOfWorkTest, HasNoOwnerOrRequest)
    {
        const Core::RollbackUnitOfWork rollback;
        EXPECT_EQ(rollback.GetOwnerId(), 0u);
        EXPECT_EQ(rollback.GetRequestId(), Core::kInvalidRUID);
        EXPECT_TRUE(rollback.IsEmpty());
    }
}
