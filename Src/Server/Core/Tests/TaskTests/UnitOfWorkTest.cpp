#include <gtest/gtest.h>

#include "Server/Core/Src/Task/UnitOfWork.h"

namespace
{
    using Core::ITask;
    using Core::Paired;
    using Core::UnitOfWork;

    // 값 하나를 바꾼 기록. New/Prev 짝으로 들고 있어 성공이면 New 를 내보내고, 실패면 Prev 로 되돌린다.
    class GoldTask final : public ITask
    {
    public:
        static constexpr uint16_t kKind = 7;
        [[nodiscard]] uint16_t Kind() const noexcept override { return kKind; }
        void Set(const int64_t newGold, const int64_t prevGold) { _gold.Set(newGold, prevGold); }
        [[nodiscard]] const Paired<int64_t>& Gold() const noexcept { return _gold; }

    private:
        Paired<int64_t> _gold;
    };

    class NameTask final : public ITask
    {
    public:
        [[nodiscard]] uint16_t Kind() const noexcept override { return 8; }
        void Set(std::string newName, std::string prevName) { _name.Set(std::move(newName), std::move(prevName)); }
        [[nodiscard]] const Paired<std::string>& Name() const noexcept { return _name; }

    private:
        Paired<std::string> _name;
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

    TEST(PairedTest, KeepsNewAndPrevTogether)
    {
        Paired<int64_t> value;
        value.Set(150, 100);
        EXPECT_EQ(value.New(), 150);
        EXPECT_EQ(value.Prev(), 100);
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
        auto& gold = work.AddTask<GoldTask>(int64_t{150}, int64_t{100});
        work.AddTask<NameTask>(std::string("new"), std::string("old"));

        EXPECT_FALSE(work.IsEmpty());
        ASSERT_EQ(work.Tasks().size(), 2u);
        EXPECT_EQ(&gold, work.Tasks()[0].get()) << "돌려준 참조가 목록 안의 그 태스크다";
        EXPECT_EQ(work.Tasks()[0]->Kind(), GoldTask::kKind);
        EXPECT_EQ(gold.Gold().New(), 150);
        EXPECT_EQ(gold.Gold().Prev(), 100);
        const auto& name = static_cast<const NameTask&>(*work.Tasks()[1]);
        EXPECT_EQ(name.Name().New(), "new");
        EXPECT_EQ(name.Name().Prev(), "old");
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
        work.AddTask<GoldTask>(int64_t{1}, int64_t{0});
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
