#include "pch.h"
#include "Server/Core/Src/Task/UnitOfWork.h"
#include "Server/Core/Src/Metrics/AllocCounters.h"

namespace Core
{
    UnitOfWork::UnitOfWork(const uint64_t ownerId, const RUID requestId)
        : _ownerId(ownerId)
        , _requestId(requestId)
    {
        // 부하 지표(켰을 때만): 작업 단위 하나(태스크 목록은 AddTask 에서 센다)
        CountAlloc(EAllocSite::UnitOfWork);
    }
}
