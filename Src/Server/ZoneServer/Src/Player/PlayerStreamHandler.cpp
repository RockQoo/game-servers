#include "pch.h"
#include "Player/PlayerStreamHandler.h"

#include "Player/Player.h"
#include "Unit/CombatComponent.h"
#include "Player/PlayerContents.h"
#include "Unit/MoveComponent.h"
#include "Zone/Zone.h"

#include "Server/Common/Src/BotState.h"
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
    Table().Register(&PlayerStreamHandler::HandleBotState);

    // 콘텐츠·컴포넌트의 패킷은 각자 등록한다: 패킷을 늘릴 때 이 파일을 고치지 않게.
    MoveComponent::RegisterHandlers(Table());
    PlayerContents::Register(Table());
    CombatComponent::RegisterHandlers(Table());
}

void PlayerStreamHandler::Dispatch(const PlayerContext& context, const PacketId packetId,
                                   const std::span<const byte> payload)
{
    Table().Dispatch(packetId, context, payload);
}

void PlayerStreamHandler::HandleChat(const PlayerContext& context, Common::C2ZChat&& packet)
{
    // 여기서 본다: 넘긴 채 보내면 Z2CChatNotify 가 프레임 상한을 넘어 그 링크 전원이 끊기고(ContentLimit.h), 깨진 바이트가 존 전원에 퍼진다.
    // 정상 클라이언트는 이미 자르므로 걸리면 조작이다. 돌려줄 오류 통로(작업 단위)가 없어 로그만 남기고 버린다.
    if (packet.message.size() > Common::kMaxChatBytes || !Core::IsValidUtf8(packet.message))
    {
        LOG.Warning(ELogCategory::Zone, "채팅 거절(길이 초과 또는 잘못된 UTF-8)")
            .KV("ClientSessionId", context.player.GetClientSessionId())
            .KV("Bytes", packet.message.size());
        return;
    }

    // 존 전체로 퍼지므로 한 접속이 몰아 보내면 존 전원의 보내기와 BROADCAST 가 그만큼 는다. 정상 클라이언트·봇은 상한보다 한참 드물다.
    const auto& limits = context.zone.GetLimits();
    const auto now = context.receivedAt != std::chrono::steady_clock::time_point{} ? context.receivedAt : std::chrono::steady_clock::now();
    if (const auto gate = context.player.TakeChatToken(now, limits.chatRatePerSec, limits.chatBurst); gate != Player::EChatGate::Allowed)
    {
        if (gate == Player::EChatGate::DroppedFirst)
        {
            LOG.Warning(ELogCategory::Zone, "채팅 초과로 버림(이어서 넘는 동안은 남기지 않는다)")
                .KV("PlayerId", context.player.GetPlayerId()).KV("RatePerSec", limits.chatRatePerSec).KV("Burst", limits.chatBurst);
        }
        return;
    }

    const Common::Z2CChatNotify notify{
        .senderPlayerId = context.player.GetPlayerId(),
        .message = std::move(packet.message),
    };

    Common::AssertDirection<Common::Z2CChatNotify, Common::EPacketDirection::Z2C>();
    context.zone.Fanout(Common::Z2CChatNotify::kPacketId, Common::ToBytes(notify));
}

void PlayerStreamHandler::HandleBotState(const PlayerContext& context, const Common::C2ZBotState& packet)
{
    auto& player = context.player;
    const auto kind = player.GetBotKind();
    if (kind == Common::EBotKind::None || packet.state == Common::EBotState::None || !Common::IsKnownBotState(packet.state))
    {
        // 사람 접속이 보냈다는 것 자체가 이상 신호라 한 번은 남기고, 패킷마다 남기면 로그가 그만큼 늘어 그 뒤는 세기만 한다.
        // 재현: ZoneFlowBotStateTest.StateFromAPlayerWhoIsNotABotIsDropped
        if (player.NoteRejectedBotState())
        {
            LOG.Warning(ELogCategory::Zone, "봇이 아닌 접속의 봇 상태 알림 또는 모르는 상태, 버림(이 접속에서 처음, 그 뒤는 세기만)")
                .KV("PlayerId", player.GetPlayerId()).KV("BotKind", std::to_underlying(kind))
                .KV("State", std::to_underlying(packet.state));
        }
        return;
    }
    if (player.GetBotState() == packet.state)
    {
        return;
    }

    player.SetBotState(packet.state);
    context.zone.NotifyVisible(player.GetUnitId(), Common::Z2CBotStateNotify{
        .unitId = player.GetUnitId(),
        .botKind = kind,
        .botState = packet.state,
    });
}
