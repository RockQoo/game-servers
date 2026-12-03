#include "pch.h"
#include "Player/PlayerStreamHandler.h"

#include "Player/Player.h"
#include "Player/PlayerCombat.h"
#include "Player/PlayerMail.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Base/Utf8.h"

namespace
{
    // 이동 요청 하나가 옮길 수 있는 최대 거리(월드 단위). 존 한 변(100)과 같다.
    constexpr float kMaxMoveStep = 100.0f;

    PlayerPacketDispatcher& Table()
    {
        static PlayerPacketDispatcher s_table;
        return s_table;
    }
}

void PlayerStreamHandler::Init()
{
    Table().Register(&PlayerStreamHandler::HandleMove);
    Table().Register(&PlayerStreamHandler::HandleChat);

    // 콘텐츠 패킷은 콘텐츠가 스스로 등록한다 -- 우편 패킷을 하나 늘릴 때 이 파일을 고칠
    // 일이 없어야 콘텐츠마다 파일을 나눈 의미가 있다.
    PlayerMail::Register(Table());
    PlayerCombat::Register(Table());
}

void PlayerStreamHandler::Dispatch(const PlayerContext& context, const PacketId packetId,
                                   const std::span<const byte> payload)
{
    Table().Dispatch(packetId, context, payload);
}

void PlayerStreamHandler::HandleMove(const PlayerContext& context, const Common::C2ZMove& packet)
{
    // ① 검증. 지금은 형식 검사뿐이고(디스패치 앞에서 끝난다), 속도 클램프·어뷰즈 검사·
    //    사망/이동금지 상태 확인이 붙을 자리가 여기다 -- 직전 위치를 읽어야 하는데 그게
    //    이 레인에서 안전한 이유가 MoveModel 을 유닛 소유로 둔 이유다(MoveModel.h 주석).
    // ② 요청만 기록한다. 실제 위치 확정과 경계 판정은 TICK 이 다음 틱에 한다.
    //
    // **유한한 값이고, 한 번에 존 하나보다 멀리 가지 않는 요청만 받는다.** NaN 은 경계 판정을
    // 통과해 존 이동으로 번지고(std::clamp 도 NaN 을 그대로 돌려준다), 전원에게 그대로 팬아웃된다.
    // 거리 상한은 시간 기반 속도 검사가 아니라 "월드 끝에서 끝으로 순간이동"을 막는 선이다.
    const float x = packet.move.x;
    const float y = packet.move.y;
    if (context.player.Combat().IsDead())
    {
        // 죽은 사람은 부활할 때까지 제자리다. 클라이언트도 막지만 서버가 권위다.
        return;
    }
    {
        auto move = context.player.Move().WLock();
        const float dx = x - move->GetRequestedX();
        const float dy = y - move->GetRequestedY();
        if (!std::isfinite(x) || !std::isfinite(y) || dx * dx + dy * dy > kMaxMoveStep * kMaxMoveStep)
        {
            LOG.Warning(ELogCategory::Zone, "받을 수 없는 이동 좌표, 버림")
                .KV("PlayerId", context.player.GetPlayerId()).KV("X", x).KV("Y", y);
            return;
        }
        move->RequestMove(x, y);
    }

    // ③ 통지는 틱을 기다리지 않고 즉시, **움직인 사람 둘레(AOI)에만.** 요청(C2ZMove)과 통지(Z2CMoveNotify)는
    //    id도 본문도 다르다 -- 받는 쪽은 "누가" 움직였는지 알아야 하므로 유닛 id 를 앞에 붙인다.
    //    둘레는 격자에 기록된 칸 기준이라 칸을 막 넘은 이동은 한 틱 늦게 반영된다(그 사이 새 둘레는 출현 통지로 받는다).
    context.zone.NotifyNear(context.player.GetUnitId(), Common::Z2CMoveNotify{context.player.GetUnitId(), packet.move});
}

void PlayerStreamHandler::HandleChat(const PlayerContext& context, Common::C2ZChat&& packet)
{
    // **길이 상한과 UTF-8 은 여기서 본다.** 넘긴 채로 보내면 Z2CChatNotify가 프레임 상한을 넘어 그 링크에 붙은
    // 전원의 연결이 끊기고(ContentLimit.h), 깨진 바이트는 존 전원의 화면에 그대로 퍼진다. 정상 클라이언트는
    // 입력창에서 이미 자르고 UTF-8 로만 보내므로 걸리면 조작이다. 채팅은 UnitOfWork가 없어 돌려줄 오류 통로가
    // 없으니 남기고 버린다.
    if (packet.message.size() > Common::kMaxChatBytes || !Core::IsValidUtf8(packet.message))
    {
        LOG.Warning(ELogCategory::Zone, "채팅 거절(길이 초과 또는 잘못된 UTF-8)")
            .KV("ClientSessionId", context.player.GetClientSessionId())
            .KV("Bytes", packet.message.size());
        return;
    }

    const Common::Z2CChatNotify notify{
        .senderPlayerId = context.player.GetPlayerId(),
        .message = std::move(packet.message),
    };

    Common::AssertDirection<Common::Z2CChatNotify, Common::EPacketDirection::Z2C>();
    context.zone.Fanout(Common::Z2CChatNotify::kPacketId, Common::ToBytes(notify));
}
