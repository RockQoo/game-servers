#pragma once

#include "App/ZoneDef.h"

#include "Server/Core/Src/Network/IPacketHandler.h"
#include "Server/Core/Src/Network/SessionHolder.h"

// World 와의 연결 하나의 IPacketHandler. **연결이 zoneId 하나당 하나라 이것도 존마다 하나다.**
//
// **여기 있는 것은 전부 I/O 워커 스레드(그 세션이 묶인 완료 포트 스레드)에서 돈다.** 하는 일은 하나 --
// 바이트를 복사해 그 존의 LB 레인에 넣는다. 봉투를 까는 것도, 주인을 뽑는 것도 LB 가 한다.
//
// 이 소켓의 수신은 그 워커 스레드 하나로 직렬화되므로, 여기가 무거워지면 **그 존의 수신 전체**가
// 그만큼 좁아진다 -- 바이트 복사 이상을 여기에 두지 말 것.
//
// **owner 가 그 존의 zoneId 다**(W2ZHandler.cpp). 존이 여럿이면 LB 레인도 그만큼 갈리고, 한 존
// 안에서는 값이 하나뿐이라 그 존의 LB 병렬도는 1이다. 세션 id 로 두면 링크마다 id 가 1부터라
// 모든 존이 한 레인에 몰린다.
class W2ZHandler final : public Core::IPacketHandler
{
public:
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
