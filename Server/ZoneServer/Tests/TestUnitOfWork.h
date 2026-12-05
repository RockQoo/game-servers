#pragma once

#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Task/UnitOfWork.h"

// ZoneTests 공용 도구: 모델이 UnitOfWork 에 남긴 태스크를 들여다보는 통(우편·가방 테스트가 같이 쓴다).
namespace TestSupport
{
    // 태스크 목록을 들여다보려고 연다(Core::UnitOfWork 는 목록을 protected 로 둔다).
    class RecordingUnitOfWork final : public Core::UnitOfWork
    {
    public:
        RecordingUnitOfWork()
            : UnitOfWork(1, Core::kInvalidRUID)
        {
        }

        [[nodiscard]] const TaskList& GetTasks() const noexcept { return Tasks(); }
    };

    // 기록된 태스크 중 type 인 것의 수.
    [[nodiscard]] inline size_t CountTasks(const RecordingUnitOfWork& unitOfWork, const Common::ETaskType type)
    {
        return static_cast<size_t>(std::ranges::count(unitOfWork.GetTasks(), static_cast<uint16_t>(type),
                                                      [](const auto& task) { return task->Kind(); }));
    }
}
