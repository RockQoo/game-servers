#pragma once

#include "App/ZoneDef.h"

#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// 존마다 하나(연결이 존마다 하나). I/O 워커 스레드에서 돈다: 이 소켓의 수신이 그 스레드로 직렬화되므로 바이트 복사 이상을
// 두면 그 존의 수신 전체가 좁아진다. 봉투 까기·주인 뽑기는 LB 가 한다.
class W2ZHandler final : public Core::IPacketHandler
{
public:
    using UPtr = std::unique_ptr<W2ZHandler>;

    W2ZHandler(const ZoneDef& def, Core::SessionHolder& worldLink);

    void OnSessionOpened(const Core::Session::SPtr& session) override;
    void OnPacket(const Core::Session::SPtr& session,
                  const Core::PacketHeader& header,
                  const std::span<const byte> payload) override;
    void OnClosed(const Core::Session::SPtr& session, const std::error_code& reason) override;

private:
    const ZoneDef _def;
    Core::SessionHolder& _worldLink;
};
