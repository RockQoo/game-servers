#include "pch.h"
#include "Handler/C2GHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"

C2GHandler::C2GHandler(Core::SessionManager& sessionManager, Core::SessionHolder& worldLink,
                       const std::chrono::milliseconds loginTimeout, Clock clock)
    : _sessionManager(sessionManager)
    , _worldLink(worldLink)
    , _loginTimeout(loginTimeout)
    , _clock(std::move(clock))
{
}

void C2GHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    _sessionManager.Add(session);

    const auto worldSession = _worldLink.Get();
    if (!worldSession)
    {
        // **받아 두지 않고 끊는다.** 접속 통지를 못 보낸 세션은 World 에 등록되지 않아, 나중에
        // World 가 붙어도 그 클라이언트의 로그인은 응답 없이 버려진다. 끊어 주면 클라이언트가
        // 다시 접속해 정상 경로를 탄다.
        LOG.Warning(ELogCategory::World, "World 연결이 아직 없어 클라이언트 접속을 끊는다")
            .KV("SessionId", session->Id());
        session->Close();
        return;
    }

    // 첫 패킷(로그인)을 기다리기 시작한다. World 에 접속 통지를 보내기 전에 넣는다 -- 통지 뒤에 넣으면 그 사이 온 첫 패킷이
    // 표에서 빼기를 먼저 해 버려, 첫 패킷을 보낸 연결이 기다리는 연결로 남는다.
    if (_loginTimeout > std::chrono::milliseconds::zero())
    {
        const std::lock_guard lock(_pendingMutex);
        _pendingLogins.insert_or_assign(session->Id(), PendingLogin{.session = session, .openedAt = _clock()});
        _pendingCount.store(_pendingLogins.size(), std::memory_order_release);
    }

    // 누구인지는 봉투의 clientSessionId 가 말한다. 클라이언트 패킷과 같은 G2WRelay 봉투라 World 에서 같은 순서로 처리된다.
    Common::SendRelay(worldSession, PacketId::G2WRelay, session->Id(), Common::G2WClientConnected{});

    LOG.Info(ELogCategory::Client, "클라이언트 접속").KV("SessionId", session->Id())
        .KV("Remote", session->RemoteAddress());
}

void C2GHandler::OnPacket(const Core::Session::SPtr& session,
                                     const Core::PacketHeader& header,
                                     const std::span<const byte> payload)
{
    // 첫 패킷이 왔다 -- 접속 직후 시간 초과 대상에서 뺀다. 무엇이든 첫 패킷이면 된다(금지 패킷은 아래에서 어차피 끊긴다).
    // 그 뒤 로그인하지 않고 조용해지는 연결은 World 가 같은 무패킷 시간 초과로 끊으라고 지시한다(KeepAlivePolicy, 로그인 전 연결 포함).
    // **연결마다 첫 패킷에서 한 번만 표를 본다**(2차 리뷰 C1-06). 패킷마다 보면 첫 패킷을 기다리는 연결이 하나라도 있는 동안(봇 램프업,
    // 접속이 계속 들어오는 공개 서버) 로그인한 사람들의 이동·ping 까지 전부 I/O 워커끼리 같은 표 잠금을 잡는다. 두 번째 패킷부터는
    // 세션의 원자값 읽기 하나로 지나간다.
    if (session->TryMarkFirstPacket())
    {
        ForgetPendingLogin(session->Id());
    }

    // **클라이언트가 보낼 수 있는 대역(C2Z·C2W)인지만 본다.** 대역 산술 한 번이라 패킷이 늘어도
    // 이 코드는 안 바뀐다 -- 여기서 패킷별 크기 표를 들면 새 패킷마다 Gateway 도 같이
    // 고쳐야 하고, 잊으면 새 패킷이 여기서 조용히 막힌다.
    //
    // World 도 봉투 안쪽을 같은 판정으로 한 번 더 본다(BasicProcessor::HandleFromClient -- 예: 클라이언트가 보낸 W2ZEnterZone 은
    // 한 홉 더 가 World 에서 Warning 과 함께 버려진다). 그래도 여기서 보는 이유는 둘이다: World 는 버릴 수만 있고 그 클라이언트
    // 연결을 끊을 수 없다. 그리고 G2W 대역(접속·끊김 알림)은 World 가 Gateway 가 직접 실은 것으로 믿고 그 판정보다 먼저 처리하므로,
    // 클라이언트가 그 id 를 실어 보내는 것은 여기서만 막힌다.
    //
    // **버리지 않고 바로 끊는다**(2026-12-07 결정). 정상 클라이언트는 이 대역 밖 id 를 보내지 않으므로 받았다면
    // 조작이거나 프로토콜이 어긋난 것이고, 그 연결이 보내는 뒤 패킷도 믿을 수 없다. 끊기는 Session::Close 그대로라
    // 평소 끊김과 같은 길(OnClosed → World 에 G2WClientDisconnected)을 탄다. 로그는 바로 파일에 남는 Warning 이다.
    if (!Common::IsClientPacket(header.id))
    {
        LOG.Warning(ELogCategory::Client, "클라이언트가 보낼 수 없는 패킷, 연결을 끊는다")
            .KV("ClientSessionId", session->Id()).KV("PacketId", header.id)
            .KV("BodyBytes", header.bodySize).KV("Remote", session->RemoteAddress());
        session->Close();
        return;
    }

    const auto worldSession = _worldLink.Get();
    if (!worldSession)
    {
        return;
    }

    worldSession->SendPacket(PacketId::G2WRelay,
                             Common::WrapRelay(session->Id(), header.id, payload));
}

void C2GHandler::OnClosed(const Core::Session::SPtr& session, const std::error_code& /*reason*/)
{
    _sessionManager.Remove(session->Id());
    ForgetPendingLogin(session->Id());

    if (const auto worldSession = _worldLink.Get())
    {
        Common::SendRelay(worldSession, PacketId::G2WRelay, session->Id(), Common::G2WClientDisconnected{});
    }

    LOG.Info(ELogCategory::Client, "클라이언트 접속 종료").KV("SessionId", session->Id());
}

void C2GHandler::ForgetPendingLogin(const Core::SessionId sessionId)
{
    if (_pendingCount.load(std::memory_order_acquire) == 0)
    {
        return;
    }

    const std::lock_guard lock(_pendingMutex);
    _pendingLogins.erase(sessionId);
    _pendingCount.store(_pendingLogins.size(), std::memory_order_release);
}

std::unique_ptr<Core::RepeatingTimer> C2GHandler::StartLoginTimeoutTimer(const std::chrono::milliseconds checkInterval)
{
    if (_loginTimeout <= std::chrono::milliseconds::zero())
    {
        return nullptr;
    }

    // 콜백은 스레드풀 스레드에서 표를 훑고 Close 만 부른다(닫기는 세션의 I/O 워커가 한다).
    auto timer = std::make_unique<Core::RepeatingTimer>();
    timer->Start(checkInterval, [this] { static_cast<void>(CloseLoginTimeouts()); });
    return timer;
}

size_t C2GHandler::CloseLoginTimeouts()
{
    if (_loginTimeout <= std::chrono::milliseconds::zero() || _pendingCount.load(std::memory_order_acquire) == 0)
    {
        return 0;
    }

    // 고르기는 잠금 안에서, 닫기는 잠금 밖에서 한다(Close 가 워커에 일을 넣을 뿐이라 막히지 않지만 잠금을 쥔 채 남의 일을 부르지 않는다).
    const auto now = _clock();
    std::vector<std::pair<Core::Session::SPtr, std::chrono::milliseconds>> expired;
    {
        const std::lock_guard lock(_pendingMutex);
        for (auto it = _pendingLogins.begin(); it != _pendingLogins.end();)
        {
            const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.openedAt);
            if (waited < _loginTimeout)
            {
                ++it;
                continue;
            }
            if (auto session = it->second.session.lock())
            {
                expired.emplace_back(std::move(session), waited);
            }
            it = _pendingLogins.erase(it);
        }
        _pendingCount.store(_pendingLogins.size(), std::memory_order_release);
    }

    for (const auto& [session, waited] : expired)
    {
        LOG.Warning(ELogCategory::Client, "접속 뒤 첫 패킷이 없어 연결을 끊는다")
            .KV("ClientSessionId", session->Id()).KV("WaitedMs", waited.count())
            .KV("TimeoutMs", _loginTimeout.count()).KV("Remote", session->RemoteAddress());
        session->Close();
    }
    return expired.size();
}
