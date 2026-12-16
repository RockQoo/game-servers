#pragma once

#include "Server/Core/Src/Network/TcpKeepAlive.h"

namespace Core
{
    // 전제: 소켓을 만들기 전에 부른다. WSACleanup 은 부르지 않는다: 일찍 부르면 아직 닫히는 중인 소켓이 깨진다.
    void InitWinsock();

    // 실패하면 INVALID_SOCKET.
    [[nodiscard]] SOCKET CreateOverlappedSocket();

    [[nodiscard]] std::error_code MakeSystemError(DWORD error) noexcept;

    // "a.b.c.d:port"
    [[nodiscard]] std::string FormatAddress(const sockaddr* address);

    // 확장 함수라 주소를 런타임에 얻어야 한다. 처음 부를 때 한 번 얻어 둔다. 실패하면 예외.
    struct WinsockExtensions
    {
        LPFN_ACCEPTEX acceptEx{nullptr};
        LPFN_GETACCEPTEXSOCKADDRS getAcceptExSockaddrs{nullptr};
        LPFN_CONNECTEX connectEx{nullptr};
    };
    [[nodiscard]] const WinsockExtensions& GetWinsockExtensions();

    // Nagle 을 끈다: 켜 두면 작은 패킷이 앞 패킷 ACK 를 기다리며 수십 ms 묶인다. 묶음은 앱이 직접 모은다.
    void SetNoDelay(SOCKET socket);

    // 꺼진 설정이면 아무것도 안 한다. 실패하면 Warning 후 false(연결은 그대로 쓸 수 있다).
    bool TrySetKeepAlive(SOCKET socket, const TcpKeepAlive& keepAlive);
}
