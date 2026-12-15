#pragma once

#include "Player/PlayerContext.h"

#include "Server/Common/Src/Packet/ZonePackets.h"

// 표는 프로세스에 한 벌이다(사람·존마다 두면 접속 수만큼 복제된다). 등록은 Init 한 번뿐이고 그 뒤 읽기 전용이라
// BASIC 레인의 여러 스레드가 동시에 Dispatch 해도 안전하다. 첫 호출 때 자동으로 채우지 않는다: 등록 시점이 코드에 보여야 추적된다.
class PlayerStreamHandler final
{
public:
    PlayerStreamHandler() = delete;

    // 기동 때 한 번. 부르지 않으면 모든 패킷이 미등록으로 버려진다.
    static void Init();

    static void Dispatch(const PlayerContext& context, const PacketId packetId,
                         const std::span<const byte> payloadBytes);

private:
    // 상태를 바꾸지 않고 브로드캐스트뿐인 것만 여기 둔다. 작업 단위를 여는 콘텐츠·컴포넌트의 패킷은 각자 파일에서 받는다.
    static void HandleChat(const PlayerContext& context, Common::C2ZChat&& packet);

    // 봇(World 가 W2ZEnterZone::botKind 로 표시한 접속)의 상태 알림만 받는다. 사람이 보낸 것은 버리고 Warning(자세히: Docs/offline-mode.html).
    static void HandleBotState(const PlayerContext& context, const Common::C2ZBotState& packet);
};
