#pragma once

#include "Server/Core/Src/Packet/PacketDispatcher.h"
#include "Server/Common/Src/PacketId.h"

class Player;
class Zone;

// 호출마다 스택으로 든다: 처리기·표의 멤버로 두면 표를 공유하는 BASIC 레인의 여러 스레드가 서로 덮어쓴다.
struct PlayerContext
{
    Player& player;
    Zone& zone;

    // 존 이동 중 요청을 World 로 되돌릴 때 쓰는 원본(BounceToWorld). 수신 버퍼를 가리켜 핸들러 밖으로 들고 나가면 안 된다.
    PacketId packetId;
    std::span<const byte> payloadBytes;

    // LB 가 받은 시각(FromWorldStreamBody::receivedAt). 기본값이면 처리 시각을 쓴다(테스트가 처리기를 직접 부를 때).
    std::chrono::steady_clock::time_point receivedAt{};
};

using PlayerPacketDispatcher = Core::PacketDispatcher<PacketId, PlayerContext>;
