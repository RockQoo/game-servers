#pragma once

#include "Server/Common/Src/PacketId.h"

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/Ids.h"
#include "Server/Common/Src/MailInfo.h"
#include "Server/Common/Src/Packet/ZonePackets.h"

#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"

// World <-> Zone 링크의 패킷. 모두 필드를 SERIALIZE_FIELDS 에 적은 순서대로 싣는다.
//
// **사람 단위 패킷은 봉투(W2ZPlayerStream / Z2WPlayerStream, RelayEnvelope.h) 안에 실린다.** 누구 것인지
// (playerId)와 어느 접속인지(clientSessionId)는 봉투가 말하므로 여기 구조체에는 없다 -- 받는 쪽 핸들러가
// 봉투 값을 문맥으로 받는다.
namespace Common
{
    // 존이 자기 담당 사각형을 알려온다. World는 이 사각형만으로 라우팅하므로 존 배치 규칙
    // (격자든 CSV든)을 알 필요가 없다 -- 배치를 바꿔도 World 코드는 그대로다.
    //
    // 채널이 다르면 같은 zoneId 를 여러 프로세스가 등록한다. World 는 (zoneId, channel) 로 가른다.
    struct Z2WZoneRegister
    {
        static constexpr PacketId kPacketId = PacketId::Z2WZoneRegister;

        ZoneId zoneId;
        ChannelId channel;
        float xMin{};
        float xMax{};
        float yMin{};
        float yMax{};

        SERIALIZE_FIELDS(zoneId, channel, xMin, xMax, yMin, yMax)
    };

    // 플레이어 한 명을 이 존에 들여보내는 요청(W2ZEnterZone, Packet/WorldPackets.h)의 머리. 어디로, 어느 좌표에.
    struct W2ZEnterZoneHead
    {
        // **목표 존.** 한 Zone 프로세스가 존 여러 개를 호스팅하므로 어디로 들어갈지 명시한다.
        ZoneId zoneId;
        float x{};
        float y{};

        SERIALIZE_FIELDS(zoneId, x, y)
    };

    // 존이 "이 플레이어가 내 사각형을 벗어났다"고 올린다. **필드는 W2ZEnterZoneHead와 같지만
    // zoneId의 뜻이 반대다** -- 목표 존이 아니라 보내는 쪽(현재) 존이고, World 로그용일 뿐
    // 실제 라우팅 대상은 x/y로 정해진다. 그래서 구조체를 따로 둔다(ToEnterZoneHead가 그 경계다).
    struct Z2WZoneTransfer
    {
        static constexpr PacketId kPacketId = PacketId::Z2WZoneTransfer;

        ZoneId zoneId;  // 보내는 쪽(현재) 존
        float x{};
        float y{};

        SERIALIZE_FIELDS(zoneId, x, y)
    };

    // 이 존에서 빠지는 이유. 존 이동이면 받는 존이 보던 사람에게서 지우지 않고 고스트로 바꿔 남긴다.
    enum class ELeaveReason : uint8_t
    {
        Disconnect = 0,   // 접속 종료
        Handoff = 1,      // 다른 존으로 이동
    };

    // 이 존에서 그 사람을 빼라는 지시. 누구인지는 봉투가 말하고, 본문은 이유만 싣는다.
    // **이유는 World 가 정한다** -- 경계 너머로 가는 이동은 틱이 취소하고 위치가 존 안에 남으므로,
    // 존이 좌표만 보고는 존 이동과 접속 종료를 가릴 수 없다.
    struct W2ZLeaveZone
    {
        static constexpr PacketId kPacketId = PacketId::W2ZLeaveZone;

        ELeaveReason reason{ELeaveReason::Disconnect};

        SERIALIZE_FIELDS(reason)
    };

    // 존이 W2ZLeaveZone 을 끝냈다는 응답. **두 단계 퇴장의 두 번째 단계다** -- World 는 접속
    // 종료를 받아도 캐시를 바로 지우지 않고 이 응답을 기다린다. 존은 그 사람의 변경을 모두
    // 보낸 뒤에 이걸 보내므로(같은 링크라 순서가 유지된다), 종료 직전 요청의 UnitOfWork 가
    // 캐시보다 늦게 도착해 버려지는 일이 없다.
    //
    // 플레이어가 존에 없었어도 보낸다 -- World 는 이 응답이 와야 캐시를 지운다.
    struct Z2WLeaveZoneDone
    {
        static constexpr PacketId kPacketId = PacketId::Z2WLeaveZoneDone;

        ZoneId zoneId;      // 응답한 존. 핸드오프로 떠난 존의 응답과 가르는 데 쓴다

        SERIALIZE_FIELDS(zoneId)
    };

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
    // 존 경계에서 kGhostBand 안의 유닛을 옆 존에 복제해(고스트) 경계 너머까지 보이게 한다.
    //
    //   보내는 존  틱마다 경계 띠 안의 유닛 **전부**를 한 벌로 싣는다(상태 기반 -- 빠진 유닛은 받는 존이 지운다).
    //             그 유닛들에 대한 전투 통지(공격·피격, 죽음, 부활)도 같은 조각에 싣는다.
    //   World    받을 존마다 그 존 근처(사각형을 띠만큼 넓힌 안)의 것만 골라 넘긴다(경로 A). 같은 채널끼리만.
    //   받는 존  시야 격자를 띠만큼 넓혀 두고 고스트를 거기 넣는다. 그래서 평소의 Near/Far 통지가 그대로 나간다.
    //
    // 상태와 통지가 **같은 링크·같은 조각**으로 가므로, 받는 쪽에서 통지가 그 고스트보다 먼저 도착하는 일이 없다.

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

    // 고스트 하나의 이번 틱 상태.
    struct GhostState
    {
        UnitAppearInfo unit;

        // 존 이동 중이다(곧 옆 존의 진짜 유닛이 된다). 받는 존은 이 유닛이 다음 조각에서 빠져도 잠깐 남겨 둔다 --
        // 진짜로 들어오는 입장과 고스트가 빠지는 조각은 다른 길로 와서 순서가 갈릴 수 있고, 그 틈에 깜빡인다.
        bool handingOff{};

        SERIALIZE_FIELDS(unit, handingOff)
    };

    // 고스트에 대한 클라이언트 통지 하나(아래 GhostNotifies 목록의 패킷). 받는 존이 그 고스트를 보는 사람에게 같은 범위
    // (Near 또는 Near + Far)로 그대로 보낸다.
    struct GhostEvent
    {
        UnitId subject;          // 누구 둘레에 보낼까(공격이면 맞은 쪽)
        Position position;       // 그 유닛 자리. World 가 받을 존을 고를 때 쓴다
        bool visibleRange{};     // false = Near(3x3)에만, true = Near + Far(5x5)
        uint16_t innerPacketId{};
        std::vector<byte> payload;

        SERIALIZE_FIELDS(subject, position, visibleRange, innerPacketId, payload)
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

    // 경계 너머 타격 하나(Docs/zone-boundary-combat.html). 공격자 존이 고스트를 대상으로 판정(생존·사거리 + 여유·쿨다운)을
    // 통과시킨 것을, 그 고스트를 보내 준 존(targetZone)에 넘긴다. 받는 존은 자기 적중처럼 다음 틱에 체력을 깎는다 --
    // 사거리는 다시 보지 않는다(판정은 공격자 존이 한다, 결정 ①). 위치는 판정에 쓴 값이고 통지에 그대로 실린다.
    struct GhostHit
    {
        UnitId attacker;
        UnitId target;
        ZoneId targetZone;       // 대상의 원래 존. World 는 이 존에만 넘긴다
        SkillId skill;
        int32_t damage{};
        Position attackerAt;
        Position targetAt;

        SERIALIZE_FIELDS(attacker, target, targetZone, skill, damage, attackerAt, targetAt)
    };

    // 한 틱 한 벌의 조각. 유닛이 많으면 여러 조각으로 나누고 마지막 조각에 last 를 세운다(받는 존은 그때 빠진 고스트를 지운다).
    template <PacketId TPacketId>
    struct GhostSyncPacket
    {
        static constexpr PacketId kPacketId = TPacketId;

        // 한 조각의 상한. 상태 28바이트 x 160 = 4.5KB, 통지 최대 62바이트(머리 21 + GhostNotifies 중 가장 긴 공격 통지 41) x 32 = 2.0KB,
        // 타격 41바이트 x 24 = 1.0KB 로 프레임 본문 상한(8KB) 안이다(PacketFormatTest FullUnitAppearAndGhostSyncChunksFitInOneFrame,
        // EveryGhostNoticeFitsTheChunkBudget).
        static constexpr size_t kMaxUnits = 160;
        static constexpr size_t kMaxEvents = 32;
        static constexpr size_t kMaxHits = 24;

        ZoneId zoneId;           // 보낸(원래) 존
        ChannelId channel;
        uint64_t tickSeq{};      // 보낸 존의 틱 번호. 같은 틱의 조각은 같은 값이다
        int64_t sentAtUs{};      // 보낸 존이 보낸 시각(system_clock, 마이크로초). 받는 존이 지연을 잰다
        bool last{};
        std::vector<GhostState> units;
        std::vector<GhostEvent> events;
        std::vector<GhostHit> hits;   // 이 존의 사람이 옆 존 유닛(고스트)에게 한 타격

        SERIALIZE_FIELDS(zoneId, channel, tickSeq, sentAtUs, last, units, events, hits)
    };

    using Z2WGhostSync = GhostSyncPacket<PacketId::Z2WGhostSync>;
    using W2ZGhostSync = GhostSyncPacket<PacketId::W2ZGhostSync>;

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

    // 존이 적용한 변경 묶음. 태스크는 Common::TaskRecord(Packet/ZonePackets.h) 목록이다.
    //
    // **전부 읽히지 않으면 실패다(부분 성공이 없다).** 예전에는 핸들러가 루프 안에서 읽다가
    // 잘리면 `break` 했는데, 그 루프가 이미 열린 트랜잭션(AutoSpCommands) 안이라 **앞쪽 태스크만
    // 커밋되고 뒤쪽은 조용히 사라졌다.** 우편 지급 + 골드 차감 중 차감만 남는 식이다. 해석을
    // 디스패치 앞(FromBytes)에 두면 잘린 스트림은 아무것도 적용하지 않고 버려진다.
    //
    // **모르는 kind 는 여기서 막지 않는다.** 길이 접두 덕에 건너뛸 수 있어서, 서버 버전이
    // 섞여도 아는 태스크는 정상 처리된다. "아는 종류인가"는 핸들러가 판단한다.
    struct Z2WUnitOfWorkStream
    {
        static constexpr PacketId kPacketId = PacketId::Z2WUnitOfWorkStream;

        int64_t requestId{};
        std::vector<TaskRecord> tasks;

        SERIALIZE_FIELDS(requestId, tasks)
    };
}
