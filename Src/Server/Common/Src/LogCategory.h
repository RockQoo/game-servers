#pragma once

#include <cstdint>
#include <string_view>

namespace Common
{
    // 같은 태그는 모든 서버 로그에서 같은 뜻이어야 한다: 요청 하나를 RUID 로 쫓을 때 여러 서버 로그를 나란히 읽는다.
    // 카테고리 = 어느 노드/서브시스템 이야기인가. 값을 지워도 재사용하지 않는다.
    // Core 는 게임 개념을 모르므로 자기 Core::ELogCategory 를 따로 갖는다.
    enum class ELogCategory : uint8_t
    {
        General,
        // 게임 클라이언트 연결/릴레이
        Client,
        // Gateway 링크
        Gateway,
        // World 링크
        World,
        // 존 -- 링크든 로직이든 그 존에 관한 것
        Zone,
        // DB 레인(UnitOfWork 반영, 로그인 적재)
        Db,
        // 부하 측정용 주기 지표(intervals.perf_ms). Core 의 같은 이름과 같은 뜻
        Perf,
    };

    // Core::LogEntry 가 ADL 로 찾는다(LogCategoryType concept). 이름·namespace 를 바꾸지 말 것.
    [[nodiscard]] inline std::string_view ToString(const ELogCategory category)
    {
        switch (category)
        {
        case ELogCategory::General: return "General";
        case ELogCategory::Client:  return "Client";
        case ELogCategory::Gateway: return "Gateway";
        case ELogCategory::World:   return "World";
        case ELogCategory::Zone:    return "Zone";
        case ELogCategory::Db:      return "Db";
        case ELogCategory::Perf:    return "Perf";
        }
        return "Unknown";
    }
}

// Core 는 자기 pch 에서 Core::ELogCategory 를 노출하므로 한 TU 에 하나씩만 보인다.
using Common::ELogCategory;
