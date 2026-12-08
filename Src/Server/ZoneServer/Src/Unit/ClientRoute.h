#pragma once

#include "Server/Core/Src/Network/SessionId.h"

// 클라이언트행 통지의 받는 사람. 묶음은 gatewayLinkId 별로 만든다(BroadcastProcessor).
struct ClientRoute final
{
    uint64_t gatewayLinkId{};
    Core::SessionId clientSessionId{};

    bool operator==(const ClientRoute&) const = default;
};
