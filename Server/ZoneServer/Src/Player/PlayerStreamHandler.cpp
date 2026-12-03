#include "pch.h"
#include "Player/PlayerStreamHandler.h"

#include "Player/Player.h"
#include "Unit/CombatComponent.h"
#include "Player/PlayerLoot.h"
#include "Player/PlayerMail.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Base/Utf8.h"

namespace
{
    PlayerPacketDispatcher& Table()
    {
        static PlayerPacketDispatcher s_table;
        return s_table;
    }
}

void PlayerStreamHandler::Init()
{
    Table().Register(&PlayerStreamHandler::HandleChat);

    // 콘텐츠와 컴포넌트의 패킷은 각자 스스로 등록한다 -- 우편 패킷을 하나 늘릴 때 이 파일을 고칠
    // 일이 없어야 콘텐츠마다 파일을 나눈 의미가 있다.
    MoveComponent::RegisterHandlers(Table());
    PlayerMail::Register(Table());
    PlayerLoot::Register(Table());
    CombatComponent::RegisterHandlers(Table());
}

void PlayerStreamHandler::Dispatch(const PlayerContext& context, const PacketId packetId,
                                   const std::span<const byte> payload)
{
    Table().Dispatch(packetId, context, payload);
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
