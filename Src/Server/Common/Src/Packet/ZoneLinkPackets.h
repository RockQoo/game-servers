#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// World <-> Zone 링크의 패킷(Z2WZoneRegister·W2ZEnterZone·Z2WZoneTransfer·W2ZLeaveZone·Z2WLeaveZoneDone·고스트 조각·Z2WUnitOfWorkStream)과
// 그 안의 구조체·ELeaveReason 은 Shared/Schema/world-zone.yml 이 원본이고 Gen/WorldZone.h 로 생성된다(서버 내부 링크라 C# 은 없다).
// 패킷을 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다. 이 파일은 사람 코드(변환·고르기·통지 목록)만 둔다.
//
// **사람 단위 패킷은 봉투(W2ZPlayerStream / Z2WPlayerStream, RelayEnvelope.h) 안에 실린다.** 누구 것인지
// (playerId)와 어느 접속인지(clientSessionId)는 봉투가 말하므로 패킷 구조체에는 없다 -- 받는 쪽 핸들러가
// 봉투 값을 문맥으로 받는다.
#include "Server/Common/Gen/WorldZone.h"

namespace Common
{
    // 핸드오프 요청을 입장 요청으로 바꾼다. **zoneId의 뜻이 "보낸 존"에서 "목표 존"으로
    // 뒤집히는 지점**이라, 목표를 인자로 받아 반드시 덮어쓰게 했다 -- 같은 필드라고
    // 그냥 재해석하면 존이 자기가 보낸 zoneId로 되돌아오는 버그가 조용히 생긴다.
    [[nodiscard]] inline W2ZEnterZoneHead ToEnterZoneHead(const Z2WZoneTransfer& transfer,
                                                          const ZoneId targetZoneId) noexcept
    {
        return W2ZEnterZoneHead{.zoneId = targetZoneId, .x = transfer.x, .y = transfer.y};
    }

    // ── 고스트(경계 너머 보이기) ─────────────────────────────────────────────────
    //
    // 흐름은 Shared/Schema/world-zone.yml 머리말(GhostSyncPacket·GhostState·GhostEvent·GhostHit 도 거기). 상태와 통지가 **같은 링크·같은 조각**으로
    // 가므로, 받는 쪽에서 통지가 그 고스트보다 먼저 도착하는 일이 없다.

    // 시야 5x5 의 반지름(칸 2개 x 25). 받는 존의 경계 칸에 선 사람이 볼 수 있는 가장 먼 곳이다.
    inline constexpr float kGhostBand = 50.0f;

    // 존 사각형. 오른쪽·위쪽 끝은 포함하지 않는다(ZoneDef::Contains 와 같다).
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

        // 사방으로 by 만큼 넓힌(음수면 좁힌) 사각형.
        [[nodiscard]] constexpr ZoneRect Inflated(const float by) const noexcept
        {
            return ZoneRect{xMin - by, xMax + by, yMin - by, yMax + by};
        }

        [[nodiscard]] constexpr bool Overlaps(const ZoneRect& other) const noexcept
        {
            return xMin < other.xMax && other.xMin < xMax && yMin < other.yMax && other.yMin < yMax;
        }
    };

    // 고스트로 옆 존에 넘기는 클라이언트 통지 목록. **보내는 쪽과 받는 쪽이 같이 쓰는 한 곳이다**(리뷰 C1-01): 보내는 쪽은
    // 조각에 싣는 길(Zone::QueueGhostEvent, NotifyNear/NotifyVisible/NotifyAttack 이 부른다)에서 목록에 없는 패킷이면 빌드가 막고
    // (static_assert), 받는 쪽 Zone::UpdateAoi 는 목록의 패킷이고 그 형식으로 읽히고 열거값이 정의 안이고 본문의 유닛 id 가
    // GhostEvent::subject 와 같은 것만 넘긴다(그 밖은 버리고 센다, 패킷마다 Zone.cpp 의 SubjectOf·HasKnownValues). 따로 두면 한쪽만
    // 고쳐 레벨 업이 경계를 못 넘던 일이 생긴다. 통지는 고정 길이여야 하고, 더하면 GhostSyncPacket 의 크기 주석(통지 최대 바이트)도
    // 본다(PacketFormatTest EveryGhostNoticeFitsTheChunkBudget, EveryGhostNoticeIsFixedLength).
    template <typename... TPackets>
    struct GhostNotifyList
    {
        template <typename TPacket>
        static constexpr bool kContains = (std::is_same_v<TPacket, TPackets> || ...);

        [[nodiscard]] static constexpr bool Contains(const PacketId packetId) noexcept
        {
            return ((packetId == TPackets::kPacketId) || ...);
        }

        // 목록의 패킷마다 visitor(std::type_identity<패킷>{}) 를 부른다.
        template <typename TVisitor>
        static constexpr void ForEach(TVisitor&& visitor)
        {
            (visitor(std::type_identity<TPackets>{}), ...);
        }
    };

    using GhostNotifies = GhostNotifyList<Z2CAttackNotify, Z2CRespawnNotify, Z2CSkillNotify, Z2CLevelUpNotify>;

    // World 가 받을 존 하나 몫을 고른다: 그 존 사각형을 띠만큼 넓힌 안에 있는 상태와 통지, 그 존이 대상의 원래 존인 타격만.
    // 조각 머리(존·틱·시각·last)는 그대로 둔다 -- **고를 것이 없어도 조각은 보낸다.** 받는 존은 빈 조각을 보고서야 띠를 떠난
    // 고스트를 지운다. 타격은 위치가 아니라 존 번호로 고른다 -- 위치로 고르면 띠가 겹치는 이웃(대각선 포함) 여럿에 같은 타격이 간다.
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
