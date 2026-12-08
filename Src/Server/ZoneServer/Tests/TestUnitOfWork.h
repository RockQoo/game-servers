#pragma once

#include "Server/Common/Src/TaskKind.h"
#include "Server/Core/Src/Task/UnitOfWork.h"

namespace TestSupport
{
    // Core::UnitOfWork 는 태스크 목록을 protected 로 둔다.
    class RecordingUnitOfWork final : public Core::UnitOfWork
    {
    public:
        RecordingUnitOfWork()
            : UnitOfWork(1, Core::kInvalidRUID)
        {
        }

        [[nodiscard]] const TaskList& GetTasks() const noexcept { return Tasks(); }
    };

    [[nodiscard]] inline size_t CountTasks(const RecordingUnitOfWork& unitOfWork, const Common::ETaskType type)
    {
        return static_cast<size_t>(std::ranges::count(unitOfWork.GetTasks(), static_cast<uint16_t>(type),
                                                      [](const auto& task) { return task->Kind(); }));
    }
}
