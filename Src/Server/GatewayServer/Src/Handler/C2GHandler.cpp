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
        // 받아 두지 않고 끊는다: 접속 통지를 못 보낸 세션은 World 에 없어 로그인이 응답 없이 버려진다. 끊어야 다시 접속한다.
        LOG.Warning(ELogCategory::World, "World 연결이 아직 없어 클라이언트 접속을 끊는다")
            .KV("SessionId", session->Id());
        session->Close();
        return;
    }

    // 접속 통지보다 먼저 넣는다: 뒤에 넣으면 그 사이 온 첫 패킷이 빼기를 먼저 해 기다리는 연결로 남는다.
    if (_loginTimeout > std::chrono::milliseconds::zero())
    {
        const std::lock_guard lock(_pendingMutex);
        _pendingLogins.insert_or_assign(session->Id(), PendingLogin{.session = session, .openedAt = _clock()});
        _pendingCount.store(_pendingLogins.size(), std::memory_order_release);
    }

    // 클라이언트 패킷과 같은 G2WRelay 봉투라 World 에서 패킷과 같은 순서로 처리된다.
    Common::SendRelay(worldSession, PacketId::G2WRelay, session->Id(), Common::G2WClientConnected{});

    LOG.Info(ELogCategory::Client, "클라이언트 접속").KV("SessionId", session->Id())
        .KV("Remote", session->RemoteAddress());
}

void C2GHandler::OnPacket(const Core::Session::SPtr& session,
                                     const Core::PacketHeader& header,
                                     const std::span<const byte> payload)
{
    // 무엇이든 첫 패킷이면 뺀다(금지 패킷은 아래에서 어차피 끊긴다). 그 뒤 조용해지는 연결은 World 가 끊으라고 지시한다.
    // 연결마다 한 번만 표를 본다: 패킷마다 보면 기다리는 연결이 하나라도 있는 동안 모든 패킷이 I/O 워커끼리 표 잠금을 다툰다.
    if (session->TryMarkFirstPacket())
    {
        ForgetPendingLogin(session->Id());
    }

    // 대역만 본다(패킷별 표를 두면 새 패킷마다 Gateway 도 고쳐야 하고, 잊으면 조용히 막힌다).
    // World 도 같은 판정을 하지만 여기서도 보는 이유: World 는 버릴 수만 있고 연결을 끊지 못한다. 그리고 G2W 대역(접속·끊김 알림)은
    // World 가 Gateway 가 실은 것으로 믿고 그 판정보다 먼저 처리하므로 여기서만 막힌다.
    // 버리지 않고 끊는다: 정상 클라이언트는 보내지 않으므로 조작이나 어긋남이고 그 뒤 패킷도 믿을 수 없다.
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

    // 닫기는 잠금 밖에서: Close 는 막히지 않지만 잠금을 쥔 채 남의 일을 부르지 않는다.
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
