#pragma once

#include "Server/Core/Src/Base/BasicTypes.h"

namespace Core
{
    // Core 인프라 전용 값만 둔다. 콘텐츠 카테고리는 쓰는 프로젝트가 자기 namespace 에 정의한다(서버는 Common::ELogCategory).
    enum class ELogCategory : uint8_t
    {
        General,
        Network,
        Packet,
        Thread,
        // Scripts/perf.ps1 이 이 줄을 모은다
        Perf,
    };

    // LogEntry 가 ADL 로 찾는다.
    [[nodiscard]] inline std::string_view ToString(const ELogCategory category)
    {
        switch (category)
        {
        case ELogCategory::General: return "General";
        case ELogCategory::Network: return "Network";
        case ELogCategory::Packet:  return "Packet";
        case ELogCategory::Thread:  return "Thread";
        case ELogCategory::Perf:    return "Perf";
        }
        return "Unknown";
    }
}

// Core pch 에서만 전역에 끌어온다. 서버는 다른 pch 라 Common::ELogCategory 를 같은 이름으로 끌어와도 충돌하지 않는다.
using Core::ELogCategory;
