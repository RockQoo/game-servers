#include "pch.h"
#include "Handler/C2GHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

#include "Server/Core/Src/Network/Session.h"
#include "Server/Core/Src/Network/SessionManager.h"
#include "Server/Common/Src/Packet/RelayEnvelope.h"
#include "Server/Common/Src/PacketId.h"
#include "Server/Common/Src/Packet/LoginPackets.h"
#include "Server/Common/Src/Packet/Wire.h"

C2GHandler::C2GHandler(Core::SessionManager& sessionManager, Core::SessionHolder& worldLink)
    : _sessionManager(sessionManager)
    , _worldLink(worldLink)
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

    // 누구인지는 봉투의 clientSessionId 가 말한다. 클라이언트 패킷과 같은 G2WRelay 봉투라 World 에서 같은 순서로 처리된다.
    Common::SendRelay(worldSession, PacketId::G2WRelay, session->Id(), Common::G2WClientConnected{});

    LOG.Info(ELogCategory::Client, "클라이언트 접속").KV("SessionId", session->Id())
        .KV("Remote", session->RemoteAddress());
}

void C2GHandler::OnPacket(const Core::Session::SPtr& session,
                                     const Core::PacketHeader& header,
                                     const std::span<const byte> payload)
{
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

    if (const auto worldSession = _worldLink.Get())
    {
        Common::SendRelay(worldSession, PacketId::G2WRelay, session->Id(), Common::G2WClientDisconnected{});
    }

    LOG.Info(ELogCategory::Client, "클라이언트 접속 종료").KV("SessionId", session->Id());
}
