#pragma once

namespace Core
{
    // 받은 소켓에 거는 TCP keepalive(OS 가 하는 탐침). idle 동안 아무것도 오가지 않으면 interval 간격으로 탐침을 보내고,
    // 응답이 없으면 OS 가 연결을 끊는다 -- 그러면 걸려 있던 수신이 실패로 끝나 평소 끊김 길(OnClosed)을 탄다.
    // 애플리케이션 수준의 ping·시간 초과가 닿지 않는 반쯤 열린 연결(상대 장비가 사라짐)을 위한 마지막 그물이다.
    //
    // 어느 포트에 켤지는 부르는 쪽이 정한다(Service::AddListener). Core 는 상대가 누구인지 모른다. idle 이 0 이면 끈다(기본).
    // 설정 호출(Windows SIO_KEEPALIVE_VALS)은 WinsockExtensions.cpp 안에만 있다.
    struct TcpKeepAlive
    {
        std::chrono::milliseconds idle{};
        std::chrono::milliseconds interval{};

        [[nodiscard]] bool IsEnabled() const noexcept { return idle > std::chrono::milliseconds::zero(); }
    };
}
