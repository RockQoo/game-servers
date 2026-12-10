#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// 패킷 원본은 Shared/Schema/world-zone.yml(Gen/WorldZone.h). 이 파일은 도우미만 둔다.
// 사람 단위 패킷의 playerId·clientSessionId 는 봉투(RelayEnvelope.h)에만 있고 핸들러가 문맥으로 받는다.
#include "Server/Common/Gen/WorldZone.h"

namespace Common
{
    // zoneId 의 뜻이 "보낸 존"에서 "목표 존"으로 뒤집히는 지점이라 목표를 인자로 받아 반드시 덮어쓴다
    // -- 그냥 옮기면 존이 자기가 보낸 zoneId 로 되돌아온다.
    [[nodiscard]] inline W2ZEnterZoneHead ToEnterZoneHead(const Z2WZoneTransfer& transfer,
                                                          const ZoneId targetZoneId) noexcept
    {
        return W2ZEnterZoneHead{.zoneId = targetZoneId, .x = transfer.x, .y = transfer.y};
    }

    // 고스트 흐름은 Shared/Schema/world-zone.yml 머리말. 상태와 통지가 같은 링크·같은 조각으로 가므로
    // 받는 쪽에서 통지가 그 고스트보다 먼저 도착하지 않는다.

    // 시야 5x5 의 반지름(칸 2개 x 25). 받는 존의 경계 칸에 선 사람이 볼 수 있는 가장 먼 곳이다.
    inline constexpr float kGhostBand = 50.0f;

    // 오른쪽·위쪽 끝은 포함하지 않는다(ZoneDef::Contains 와 같아야 한다).
    struct ZoneRect
    {
        float xMin{};
        float xMax{};
        float yMin{};
        float yMax{};

        [[nodiscard]] constexpr bool Contains(const float x, const float y) const noexcept
        {
            return x >= xMin && x < xMax && y >= yMin && y < yMax;
        }

        [[nodiscard]] constexpr ZoneRect Inflated(const float by) const noexcept
        {
            return ZoneRect{xMin - by, xMax + by, yMin - by, yMax + by};
        }

        [[nodiscard]] constexpr bool Overlaps(const ZoneRect& other) const noexcept
        {
            return xMin < other.xMax && other.xMin < xMax && yMin < other.yMax && other.yMin < yMax;
        }
    };

    // 고스트로 옆 존에 넘기는 통지 목록. 보내는 쪽(Zone::QueueGhostEvent, static_assert)과 받는 쪽(Zone::UpdateAoi)이 같이 쓰는
    // 한 곳이다 -- 따로 두면 한쪽만 고쳐 통지가 경계를 못 넘는다. 통지는 고정 길이여야 하고, 더하면 GhostSyncPacket 의 크기 주석도 본다.
    // 재현: PacketFormatTest.EveryGhostNoticeFitsTheChunkBudget, PacketFormatTest.EveryGhostNoticeIsFixedLength
    template <typename... TPackets>
    struct GhostNotifyList
    {
        // 받는 존은 런타임 id 그대로 클라이언트에 넘기므로(Zone::UpdateAoi) 방향은 여기서 본다.
        static_assert(((DirectionOf(TPackets::kPacketId) == EPacketDirection::Z2C) && ...),
                      "고스트 통지는 Z2C 패킷이어야 한다 (PacketId.h 의 방향 대역)");

        template <typename TPacket>
        static constexpr bool kContains = (std::is_same_v<TPacket, TPackets> || ...);

        [[nodiscard]] static constexpr bool Contains(const PacketId packetId) noexcept
        {
            return ((packetId == TPackets::kPacketId) || ...);
        }

        template <typename TVisitor>
        static constexpr void ForEach(TVisitor&& visitor)
        {
            (visitor(std::type_identity<TPackets>{}), ...);
        }
    };

    using GhostNotifies = GhostNotifyList<Z2CAttackNotify, Z2CRespawnNotify, Z2CSkillNotify, Z2CLevelUpNotify, Z2CBotStateNotify>;

    // 고를 것이 없어도 조각은 보낸다: 받는 존은 빈 조각을 보고서야 띠를 떠난 고스트를 지운다.
    // 타격은 위치가 아니라 존 번호로 고른다 -- 위치로 고르면 띠가 겹치는 이웃 여럿에 같은 타격이 간다.
    [[nodiscard]] inline W2ZGhostSync FilterGhostSyncFor(const Z2WGhostSync& sync, const ZoneRect& target, const ZoneId targetZone)
    {
        const auto area = target.Inflated(kGhostBand);
        W2ZGhostSync out{
            .zoneId = sync.zoneId,
            .channel = sync.channel,
            .tickSeq = sync.tickSeq,
            .sentAtUs = sync.sentAtUs,
            .last = sync.last,
        };
        for (const auto& state : sync.units)
        {
            if (area.Contains(state.unit.position.x, state.unit.position.y))
            {
                out.units.push_back(state);
            }
        }
        for (const auto& event : sync.events)
        {
            if (area.Contains(event.position.x, event.position.y))
            {
                out.events.push_back(event);
            }
        }
        for (const auto& hit : sync.hits)
        {
            if (hit.targetZone == targetZone)
            {
                out.hits.push_back(hit);
            }
        }
        return out;
    }
}
