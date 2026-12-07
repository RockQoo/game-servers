#include "pch.h"
#include "Server/Core/Src/Network/WinsockExtensions.h"

#include "Server/Core/Src/Base/CoreException.h"

// SIO_KEEPALIVE_VALS·tcp_keepalive. 이 파일에서만 쓰는 Windows 전용 헤더라 pch 에 넣지 않는다.
#include <mstcpip.h>

namespace Core
{
    void InitWinsock()
    {
        static const int result = []
        {
            WSADATA data{};
            return ::WSAStartup(MAKEWORD(2, 2), &data);
        }();

        if (result != 0)
        {
            throw CoreException(ECoreErrorCode::SystemError,
                                      "WSAStartup 실패: " + std::to_string(result));
        }
    }

    SOCKET CreateOverlappedSocket()
    {
        return ::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    }

    std::error_code MakeSystemError(const DWORD error) noexcept
    {
        return {static_cast<int>(error), std::system_category()};
    }

    std::string FormatAddress(const sockaddr* address)
    {
        if (address == nullptr || address->sa_family != AF_INET)
        {
            return "unknown";
        }

        const auto* const ipv4 = reinterpret_cast<const sockaddr_in*>(address);
        char text[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text)) == nullptr)
        {
            return "unknown";
        }
        return std::string(text) + ":" + std::to_string(::ntohs(ipv4->sin_port));
    }

    namespace
    {
        template <typename TFunction>
        void LoadExtension(const SOCKET socket, GUID guid, TFunction& out)
        {
            DWORD bytes = 0;
            if (::WSAIoctl(socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid),
                           &out, sizeof(out), &bytes, nullptr, nullptr) == SOCKET_ERROR)
            {
                throw CoreException(ECoreErrorCode::SystemError,
                                          "Winsock 확장 함수를 얻지 못했다: " + std::to_string(::WSAGetLastError()));
            }
        }
    }

    const WinsockExtensions& GetWinsockExtensions()
    {
        // 정적 지역 변수 초기화는 스레드 세이프하다(C++11). 처음 부르는 스레드가 채운다.
        static const WinsockExtensions extensions = []
        {
            const SOCKET probe = CreateOverlappedSocket();
            if (probe == INVALID_SOCKET)
            {
                throw CoreException(ECoreErrorCode::SystemError,
                                          "확장 함수 조회용 소켓을 만들지 못했다: " + std::to_string(::WSAGetLastError()));
            }

            WinsockExtensions result{};
            try
            {
                LoadExtension(probe, WSAID_ACCEPTEX, result.acceptEx);
                LoadExtension(probe, WSAID_GETACCEPTEXSOCKADDRS, result.getAcceptExSockaddrs);
                LoadExtension(probe, WSAID_CONNECTEX, result.connectEx);
            }
            catch (...)
            {
                ::closesocket(probe);
                throw;
            }
            ::closesocket(probe);
            return result;
        }();
        return extensions;
    }

    void SetNoDelay(const SOCKET socket)
    {
        const BOOL enable = TRUE;
        if (::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&enable), sizeof(enable)) ==
            SOCKET_ERROR)
        {
            // 실패해도 연결은 쓸 수 있다. 지연만 늘 수 있으므로 남기고 넘어간다.
            LOG.Warning(ELogCategory::Network, "TCP_NODELAY 설정 실패").KV("Error", ::WSAGetLastError());
        }
    }

    bool SetKeepAlive(const SOCKET socket, const TcpKeepAlive& keepAlive)
    {
        if (!keepAlive.IsEnabled())
        {
            return true;
        }

        // setsockopt(SO_KEEPALIVE) 만으로는 OS 기본값(2시간 뒤 1초 간격)이라 쓸모가 없다. 시간까지 한 번에 정하는 것이 SIO_KEEPALIVE_VALS 다
        // (ms 단위, 켜기 포함). 탐침 횟수는 SIO_KEEPALIVE_VALS 로 정하지 못한다 -- MS 문서는 "Vista 이후 10회, 바꿀 수 없음"이라 적지만, Windows 10 1703 부터는
        // setsockopt(TCP_KEEPCNT)로 바꿀 수 있다(여기서는 바꾸지 않는다). 이 PC(Windows 11)에서 이 호출 뒤 getsockopt(TCP_KEEPCNT) 는 10 이었다.
        // 그래서 응답 없는 연결을 OS 가 끊는 것은 idle + interval x 10 쯤 뒤다(기본 60초 + 5초 x 10 = 약 110초, 계산값 -- 실제 끊김 시각은 재지 않았다).
        tcp_keepalive values{};
        values.onoff = 1;
        values.keepalivetime = static_cast<ULONG>(keepAlive.idle.count());
        values.keepaliveinterval = static_cast<ULONG>(keepAlive.interval.count());
        DWORD returned = 0;
        if (::WSAIoctl(socket, SIO_KEEPALIVE_VALS, &values, sizeof(values), nullptr, 0, &returned, nullptr, nullptr) ==
            SOCKET_ERROR)
        {
            LOG.Warning(ELogCategory::Network, "TCP keepalive 설정 실패").KV("Error", ::WSAGetLastError());
            return false;
        }
        return true;
    }
}
