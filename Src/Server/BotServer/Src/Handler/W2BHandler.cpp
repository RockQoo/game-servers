#include "pch.h"
#include "Handler/W2BHandler.h"

#include "Server/Common/Src/Packet/Wire.h"

void W2BHandler::OnSessionOpened(const Core::Session::SPtr& session)
{
    bool taken = false;
    {
        const std::lock_guard lock(_mutex);
        if (!_link)
        {
            _link = session;
            ++_generation;
            taken = true;
        }
    }
    if (!taken)
    {
        // 링크는 하나만: 덮으면 World 가 닫을 두 번째 연결의 닫힘이 살아 있는 첫 링크를 잊게 한다.
        // 재현: W2BHandlerTest.ASecondLinkDoesNotReplaceTheLiveOneAndIsClosed
        LOG.Warning(ELogCategory::General, "World 링크가 이미 있어 새 연결을 닫는다").KV("SessionId", session->Id());
        session->Close();
        return;
    }
    LOG.Info(ELogCategory::General, "World 링크 연결").KV("SessionId", session->Id());
}

void W2BHandler::OnPacket(const Core::Session::SPtr& session, const Core::PacketHeader& header, const std::span<const byte> payload)
{
    const auto packetId = static_cast<PacketId>(header.id);
    const auto result = Common::VisitBotWorldPacket(packetId, payload, Core::Overloaded{
        [&](const Common::W2BDevBotRegistered& /*registered*/)
        {
            const std::lock_guard lock(_mutex);
            if (_link == session)
            {
                _confirmedGeneration = _generation;
            }
        },
        [&](Common::W2BOfflineStart& start)
        {
            const std::lock_guard lock(_mutex);
            _starts.push_back(std::move(start));
        },
    });
    if (result == Core::EPacketVisit::NotHandled)
    {
        LOG.Warning(ELogCategory::General, "World 링크에서 모르는 패킷").KV("PacketId", header.id).KV("SessionId", session->Id());
    }
    else if (result == Core::EPacketVisit::Malformed)
    {
        LOG.Warning(ELogCategory::General, packetId == PacketId::W2BOfflineStart ? "오프라인 시작 패킷 해석 실패" : "개발 봇 등록 확인 패킷 해석 실패")
            .KV("SessionId", session->Id());
    }
}

void W2BHandler::OnClosed(const Core::Session::SPtr& session, const std::error_code& reason)
{
    {
        const std::lock_guard lock(_mutex);
        if (_link == session)
        {
            _link.reset();
        }
    }
    if (Core::IsClosedLocally(reason))
    {
        LOG.Info(ELogCategory::General, "World 링크 닫음").KV("SessionId", session->Id());
        return;
    }
    LOG.Warning(ELogCategory::General, "World 링크 끊김").KV("SessionId", session->Id()).KV("Reason", reason.message());
}

bool W2BHandler::HasLink()
{
    const std::lock_guard lock(_mutex);
    return _link != nullptr;
}

W2BHandler::Taken W2BHandler::Take()
{
    const std::lock_guard lock(_mutex);
    return Taken{_link, _generation, _confirmedGeneration, std::exchange(_starts, {})};
}
