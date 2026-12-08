#pragma once

namespace Core
{
    // OS 탐침. 응답이 없으면 OS 가 끊어 평소 끊김 길(OnClosed)을 탄다. 앱 수준 시간 초과가 닿지 않는
    // 반쯤 열린 연결(상대 장비가 사라짐)을 위한 마지막 그물이다. idle 0 = 끔(기본).
    struct TcpKeepAlive
    {
        std::chrono::milliseconds idle{};
        std::chrono::milliseconds interval{};

        [[nodiscard]] bool IsEnabled() const noexcept { return idle > std::chrono::milliseconds::zero(); }
    };
}
