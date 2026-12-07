#pragma once

#include "Server/Core/Src/Network/TcpKeepAlive.h"

namespace Core
{
    // Winsock 을 한 번만 초기화한다. 소켓을 만들기 전에 부른다(IoWorkerPool 생성자가 부른다).
    // WSACleanup 은 부르지 않는다 -- 프로세스가 끝날 때 OS 가 정리하고, 일찍 부르면 아직 닫히는
    // 중인 소켓이 깨진다.
    void InitWinsock();

    // 겹친 I/O(OVERLAPPED)용 TCP 소켓을 만든다. 실패하면 INVALID_SOCKET.
    [[nodiscard]] SOCKET CreateOverlappedSocket();

    // Winsock/Win32 오류 번호를 std::error_code 로. IPacketHandler::OnClosed 가 받는 형식이다.
    [[nodiscard]] std::error_code MakeSystemError(DWORD error) noexcept;

    // "a.b.c.d:port" 형태. 로그와 RemoteAddress() 에 쓴다.
    [[nodiscard]] std::string FormatAddress(const sockaddr* address);

    // AcceptEx / GetAcceptExSockaddrs / ConnectEx 는 Winsock 확장 함수라 주소를 런타임에 얻어야 한다.
    // 아무 TCP 소켓으로 한 번 물어 보면 되므로 처음 부를 때 한 번만 얻어 둔다. 실패하면 예외.
    struct WinsockExtensions
    {
        LPFN_ACCEPTEX acceptEx{nullptr};
        LPFN_GETACCEPTEXSOCKADDRS getAcceptExSockaddrs{nullptr};
        LPFN_CONNECTEX connectEx{nullptr};
    };
    [[nodiscard]] const WinsockExtensions& GetWinsockExtensions();

    // 게임 패킷은 작고 자주 나가므로 Nagle 을 끈다. 켜 두면 작은 패킷이 앞 패킷의 ACK 를 기다리며
    // 수십 ms 씩 묶일 수 있다. 여러 통을 한 번에 보내야 하는 자리는 애플리케이션이 직접 모은다
    // (Session::SendFrames).
    void SetNoDelay(SOCKET socket);

    // TCP keepalive 를 켠다(idle·interval, TcpKeepAlive 주석). 꺼진 설정이면 아무것도 하지 않는다. 실패하면 Warning 만 남기고 false
    // -- 연결은 그대로 쓸 수 있다(정리가 늦어질 뿐). Windows 전용 호출(SIO_KEEPALIVE_VALS)은 .cpp 안에만 있다.
    bool SetKeepAlive(SOCKET socket, const TcpKeepAlive& keepAlive);
}
