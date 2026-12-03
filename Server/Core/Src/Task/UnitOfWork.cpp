#include "pch.h"
#include "Server/Core/Src/Task/UnitOfWork.h"

namespace Core
{
    UnitOfWork::UnitOfWork(const uint64_t ownerId, const RUID requestId)
        : _ownerId(ownerId)
        , _requestId(requestId)
    {
    }
}
