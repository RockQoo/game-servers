#pragma once

#include "Server/Core/Src/Network/SessionId.h"
#include "Server/Core/Src/Network/IPacketHandler.h"

// 소켓 스레드라 프레임을 BASIC 레인으로 넘기기만 하고 껍질은 BasicProcessor::OnRecvStream 이 깐다.
// owner 가 게이트웨이 세션 id 인 이유: 안에 든 clientSessionId 는 껍질을 까야 나온다.
class G2WHandler final : public Core::IPacketHandler
{
public:
    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;
};
