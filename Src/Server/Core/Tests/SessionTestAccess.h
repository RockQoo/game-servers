#pragma once

#include "Server/Core/Src/Network/IoWorker.h"
#include "Server/Core/Src/Network/Session.h"

#include <future>

// 테스트가 Session 안을 보는 자리. Session 이 friend 로 연 클래스(Session.h)의 정의는 여기 하나뿐이고 제품 코드는 쓰지 않는다.
// Core 테스트(NetworkTests)와 서버 콘텐츠 테스트(Src/Server/Tests/SessionTap.h 를 거쳐 GatewayTests·WorldTests·ZoneTests)가 같이 쓴다.
namespace Core
{
    class SessionTestAccess
    {
    public:
        // 송신 적재(_pending)를 복사해 읽기만 한다. 시작하지 않은 세션(워커 스레드 없음)에서 보낸 것을 볼 때 쓴다.
        [[nodiscard]] static std::vector<byte> PendingBytes(Session& session)
        {
            const std::lock_guard lock(session._pendingMutex);
            return session._pending;
        }

        // Close()(또는 끊김)로 "더 보내지도 받지도 않는다" 표시가 섰는가. 닫기 요청이 그 자리에서 났는지 볼 때 쓴다.
        [[nodiscard]] static bool IsClosed(const Session& session)
        {
            return session._closed.load(std::memory_order_acquire);
        }

        // 소켓에서 bytes 를 한 번에 받은 것처럼 제품 수신 경로(OnRecv: 받기 버퍼 → PacketBuffer → TryExtract 루프 → 처리기)에 넣는다.
        // 그 세션이 묶인 워커 스레드에서 불러야 한다(제품에서 OnRecv 가 도는 자리). 소켓이 없어 다음 수신은 걸리지 않는다.
        static void Receive(Session& session, const std::span<const byte> bytes)
        {
            if (bytes.size() > session._receiveBuffer.size())
            {
                throw std::invalid_argument("수신 한 번은 받기 버퍼 크기까지다");
            }
            std::ranges::copy(bytes, session._receiveBuffer.begin());
            session.OnRecv(static_cast<DWORD>(bytes.size()), 0);
        }

        // 소켓에서 받아 받기 버퍼(PacketBuffer)에 쌓였지만 아직 꺼내지 않은 바이트 수. 세션의 워커에서 읽는다 --
        // 워커는 넣은 순서대로 돌므로 이것을 부르기 전에 워커에 들어간 일(닫기, 이미 끝난 수신의 완료)이 먼저 다 돈다.
        // 워커가 돌고 있어야 한다. 시간 안에 못 읽으면 std::nullopt.
        [[nodiscard]] static std::optional<size_t> BufferedReceiveBytes(const Session::SPtr& session)
        {
            auto result = std::make_shared<std::promise<size_t>>();
            auto future = result->get_future();
            session->_worker.Post([session, result] { result->set_value(session->_packetBuffer.BufferedBytes()); });
            if (future.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
            {
                return std::nullopt;
            }
            return future.get();
        }

        // 세션 소켓의 옵션 값(getsockopt, DWORD 하나)을 세션의 워커에서 읽는다(_socket 은 워커 스레드에서만 읽고 쓴다).
        // Listener 가 받은 소켓에 건 옵션(TCP keepalive 등)을 볼 때 쓴다. 워커가 돌고 있어야 한다.
        // 소켓이 닫혔거나 getsockopt 가 실패하거나 시간 안에 못 읽으면 std::nullopt.
        [[nodiscard]] static std::optional<DWORD> SocketOption(const Session::SPtr& session, const int level, const int name)
        {
            auto result = std::make_shared<std::promise<std::optional<DWORD>>>();
            auto future = result->get_future();
            session->_worker.Post([session, result, level, name] {
                DWORD value = 0;
                int length = sizeof(value);
                const bool ok = session->_socket != INVALID_SOCKET
                    && ::getsockopt(session->_socket, level, name, reinterpret_cast<char*>(&value), &length) == 0;
                result->set_value(ok ? std::optional<DWORD>{value} : std::nullopt);
            });
            if (future.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
            {
                return std::nullopt;
            }
            return future.get();
        }

        // 수신이 걸려 있는가(_recvOperation.keepAlive 가 세션을 붙잡고 있는가). DoRead 가 걸 때 채우고, 그 완료가 워커에서 돌 때
        // OnRecv 보다 먼저 비운다(Session.h SessionOperation). 읽기를 세션의 워커에 일로 넣고 결과를 future 로 돌려주므로
        // 워커 스레드(처리기 안)에서 불러도 막히지 않는다. 워커는 스레드 하나가 포트에 들어온 순서대로 돌리므로, 이것보다 먼저
        // 들어간 일(Close 가 넣은 닫기)은 먼저 돌고, 이것 뒤에 들어온 완료(이것을 넣은 뒤 건 수신의 완료나 그 취소)는 아직 돌지 않았다.
        [[nodiscard]] static std::future<bool> PostHasPendingReceive(const Session::SPtr& session)
        {
            auto result = std::make_shared<std::promise<bool>>();
            auto future = result->get_future();
            session->_worker.Post([session, result] { result->set_value(session->_recvOperation.keepAlive != nullptr); });
            return future;
        }
    };
}
