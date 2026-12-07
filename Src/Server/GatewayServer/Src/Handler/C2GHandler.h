#pragma once

#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"
#include "Server/Core/Src/Timer/RepeatingTimer.h"

namespace Core
{
    class SessionManager;
}


// 실제 게임 클라이언트를 accept하는 핸들러. 인증/게임 로직은 전혀 모른다 -- 접속 통지와
// 원본 패킷을 그대로 World로 릴레이(clientSessionId만 앞에 얹어서)하는 순수 패스스루다.
// 다른 서버 프로세스와의 Link가 아니라 실제 게임 클라이언트를 받는 쪽이지만, IPacketHandler
// 구현체는 전부 "연결 하나를 관리하는 핸들러"라는 공통점이 있어 XxxLinkHandler로 통일한다.
//
// **Gateway 가 하는 시간 판단은 하나뿐이다: 접속 직후 첫 패킷 시간 초과**(gateway.cfg client.login_timeout_ms). 붙고 나서 그 시간 안에
// 아무것도 보내지 않는 연결을 끊는다. 첫 패킷 뒤의 무패킷 시간 초과(로그인 전·뒤 모두)는 World 가 판단해 W2GDisconnectClient 로
// 지시하고(W2GHandler), Gateway 는 소켓만 닫는다. 둘 다 끊기는 평소 길(Session::Close → OnClosed → G2WClientDisconnected)이다.
class C2GHandler final : public Core::IPacketHandler
{
    // 테스트가 첫 패킷 대기 표의 잠금을 쥐어 수신이 표를 건드리는지 본다. 정의는 테스트(Tests/C2GHandlerTest.cpp)에만 있다.
    friend class C2GHandlerTestAccess;

public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // loginTimeout: 접속 뒤 첫 패킷을 기다리는 시간(0 이면 끈다). clock 은 테스트가 가짜로 바꾼다.
    C2GHandler(Core::SessionManager& sessionManager, Core::SessionHolder& worldLink,
               const std::chrono::milliseconds loginTimeout, Clock clock = &std::chrono::steady_clock::now);

    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;

    // 접속 뒤 loginTimeout 안에 첫 패킷이 없던 연결을 닫는다. 검사 타이머(GatewayApp, client.login_check_interval_ms)가 스레드풀
    // 스레드에서 부른다 -- Session::Close 는 어느 스레드에서 불러도 되고, 닫기와 종료 통지는 그 세션의 I/O 워커가 한다. 닫은 수를 돌려준다.
    size_t CloseLoginTimeouts();

    // 위 검사를 checkInterval 마다 부르는 타이머를 걸어 돌려준다(GatewayApp 이 쥐고 Join 뒤 Stop). 시한이 0(끔)이면 걸지 않고 nullptr.
    // 타이머 콜백은 스레드풀 스레드에서 돈다. 돌려준 타이머는 이 처리기보다 먼저 멈춰야 한다(this 를 잡는다).
    [[nodiscard]] std::unique_ptr<Core::RepeatingTimer> StartLoginTimeoutTimer(const std::chrono::milliseconds checkInterval);

    // 첫 패킷을 기다리는 연결 수(표 크기). 로그·테스트용이다.
    [[nodiscard]] size_t PendingLoginCount() const noexcept { return _pendingCount.load(std::memory_order_acquire); }

private:
    // 첫 패킷을 기다리는 연결. 세션은 약한 참조로만 든다 -- 표를 쥐었다고 닫힌 세션이 살아 있지 않게.
    struct PendingLogin
    {
        std::weak_ptr<Core::Session> session;
        std::chrono::steady_clock::time_point openedAt;
    };

    // 첫 패킷이 왔거나 닫혔다. 표에서 뺀다(없으면 아무것도 안 한다).
    void ForgetPendingLogin(const Core::SessionId sessionId);

    Core::SessionManager& _sessionManager;
    Core::SessionHolder& _worldLink;
    const std::chrono::milliseconds _loginTimeout;
    const Clock _clock;

    // 접속 처리(OnSessionOpened)·수신(OnPacket)은 I/O 워커 여럿, 검사는 스레드풀에서 만지므로 잠근다.
    // 수신은 연결마다 첫 패킷에서 한 번만 표를 본다(Session::TryMarkFirstPacket, 2차 리뷰 C1-06) -- 그 뒤 패킷은 잠그지 않는다.
    // _pendingCount 는 표 크기의 사본이다 -- 기다리는 연결이 없을 때(평소) 첫 패킷·닫힘·검사가 잠그지 않으려고 잠금 밖에서 먼저 본다.
    std::mutex _pendingMutex;
    std::unordered_map<Core::SessionId, PendingLogin> _pendingLogins;
    std::atomic<size_t> _pendingCount{0};
};
