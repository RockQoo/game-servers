#pragma once

#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

namespace Core
{
    class SessionManager;
}


// 클라이언트 접속·패킷을 clientSessionId 봉투에 실어 World 로 넘기는 순수 릴레이(인증·게임 로직 없음).
// Gateway 가 하는 시간 판단은 접속 직후 첫 패킷 시간 초과 하나뿐이다. 그 뒤 무패킷 시간 초과는 World 가 지시하고(W2GHandler)
// Gateway 는 소켓만 닫는다. 둘 다 평소 끊김 길(Session::Close → OnClosed → G2WClientDisconnected)이다.
class C2GHandler final : public Core::IPacketHandler
{
    // 테스트가 표 잠금을 쥐고 두 번째 패킷부터 표를 안 건드리는지 본다. 정의는 Tests/C2GHandlerTest.cpp 에만.
    friend class C2GHandlerTestAccess;

public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // loginTimeout 0 이면 끈다. clock 은 테스트가 가짜로 바꾼다.
    C2GHandler(Core::SessionManager& sessionManager, Core::SessionHolder& worldLink,
               const std::chrono::milliseconds loginTimeout, Clock clock = &std::chrono::steady_clock::now);

    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;

    // 스레드풀 스레드에서 불린다: Session::Close 는 어느 스레드에서든 되고, 닫기·종료 통지는 그 세션의 I/O 워커가 한다. 닫은 수를 돌려준다.
    size_t CloseLoginTimeouts();

    // 시한이 0(끔)이면 nullptr. 돌려준 타이머는 이 처리기보다 먼저 멈춰야 한다(this 를 잡는다).
    [[nodiscard]] std::unique_ptr<Core::RepeatingTimer> StartLoginTimeoutTimer(const std::chrono::milliseconds checkInterval);

    [[nodiscard]] size_t PendingLoginCount() const noexcept { return _pendingCount.load(std::memory_order_acquire); }

private:
    // 세션은 약한 참조로만 든다 -- 표가 닫힌 세션을 살려 두지 않게.
    struct PendingLogin
    {
        std::weak_ptr<Core::Session> session;
        std::chrono::steady_clock::time_point openedAt;
    };

    void ForgetPendingLogin(const Core::SessionId sessionId);

    Core::SessionManager& _sessionManager;
    Core::SessionHolder& _worldLink;
    const std::chrono::milliseconds _loginTimeout;
    const Clock _clock;

    // I/O 워커 여럿과 검사 스레드풀이 만지므로 잠근다. 수신은 연결마다 첫 패킷에서 한 번만 본다(TryMarkFirstPacket).
    // _pendingCount 는 표 크기 사본: 기다리는 연결이 없을 때(평소) 잠그지 않으려고 잠금 밖에서 먼저 본다.
    std::mutex _pendingMutex;
    std::unordered_map<Core::SessionId, PendingLogin> _pendingLogins;
    std::atomic<size_t> _pendingCount{0};
};
