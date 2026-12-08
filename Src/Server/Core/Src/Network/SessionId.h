#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    // Listener·Connector 마다 따로 1부터 센다(프로세스 전체에서 유일하지 않다).
    using SessionId = uint64_t;
}
