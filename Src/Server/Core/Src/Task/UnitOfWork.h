#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"
#include "Server/Core/Src/Base/RUID.h"
#include "Server/Core/Src/Task/ITask.h"
#include "Server/Core/Src/Task/PairedTask.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace Core
{
    // 한 요청 동안 태스크를 모았다가 파생 소멸자에서 커밋·롤백한다. Core 는 태스크의 뜻을 모르고 롤백은 파생이 Kind() 로 분기한다.
    // 함정: 기반 소멸자에 커밋을 두면 안 된다 -- 그때는 파생이 이미 파괴돼 가상 함수가 파생으로 가지 않는다. 파생은 final.
    // 파생 소멸자는 예외를 내보내면 안 된다(noexcept + 내부 try/catch, 나가면 terminate).
    class UnitOfWork
    {
    public:
        using TaskList = std::vector<std::unique_ptr<ITask>>;

        // requestId 발급은 콘텐츠 계층이 한다(Core 는 노드 번호를 모른다).
        UnitOfWork(const uint64_t ownerId, const RUID requestId);

        UnitOfWork(const UnitOfWork&) = delete;
        UnitOfWork& operator=(const UnitOfWork&) = delete;
        UnitOfWork(UnitOfWork&&) = delete;
        UnitOfWork& operator=(UnitOfWork&&) = delete;

        // 모델 메모리를 바꾼 직후에 부른다(불변 규칙, 자세히: ITask.h).
        template <typename TTask>
            requires IsPairedTask<TTask>
        TTask& AddTask(typename TTask::ValueType next, typename TTask::ValueType prev)
        {
            CountAlloc(EAllocSite::UnitOfWork);
            auto task = std::make_unique<TTask>(std::move(next), std::move(prev));
            TTask& ref = *task;
            _tasks.push_back(std::move(task));
            return ref;
        }

        // 덮어쓰지 않는다: 처음 난 실패가 진짜 원인이고 그 뒤는 연쇄 실패일 가능성이 높다.
        template <typename TErrorCode>
            requires std::is_enum_v<TErrorCode>
        void SetError(const TErrorCode errorCode) noexcept
        {
            if (_errorCode == 0)
            {
                _errorCode = static_cast<int32_t>(errorCode);
            }
        }

        [[nodiscard]] bool HasError() const noexcept { return _errorCode != 0; }
        [[nodiscard]] int32_t GetError() const noexcept { return _errorCode; }
        [[nodiscard]] bool IsEmpty() const noexcept { return _tasks.empty(); }
        [[nodiscard]] uint64_t GetOwnerId() const noexcept { return _ownerId; }
        [[nodiscard]] RUID GetRequestId() const noexcept { return _requestId; }

    protected:
        // 항상 스택에 둬서 가상 소멸자가 없다. protected 라 기반 포인터 delete(파생 소멸자 커밋을 건너뛰는 유일한 길)가 컴파일되지 않는다.
        ~UnitOfWork() = default;

        [[nodiscard]] const TaskList& Tasks() const noexcept { return _tasks; }

        // 롤백을 끝낸 파생이 부른다 -- 되돌린 기록을 남겨두면 두 번 되돌릴 수 있다.
        void ClearTasks() noexcept { _tasks.clear(); }

    private:
        uint64_t _ownerId;
        RUID _requestId;
        int32_t _errorCode{};
        TaskList _tasks;
    };

    // 롤백 중 모델 함수를 재사용할 때 넘긴다(쌓인 태스크는 버려진다). 원래 UnitOfWork 를 넘기면 되돌리기 태스크가
    // DB 로 나가고, 순회 중인 목록에 원소가 추가돼 반복자가 깨진다.
    class RollbackUnitOfWork final : public UnitOfWork
    {
    public:
        RollbackUnitOfWork()
            : UnitOfWork(0, kInvalidRUID)
        {
        }

        ~RollbackUnitOfWork() = default;
    };
}
