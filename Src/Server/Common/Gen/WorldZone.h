// 자동 생성 — 고치지 말 것, 원본: Shared/Schema/world-zone.yml
// 고칠 때는 원본 yml 을 고치고 Scripts/codegen.ps1 로 다시 만든다(Tools/CodeGen).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "Server/Common/Gen/Bot.h"
#include "Server/Common/Gen/Character.h"
#include "Server/Common/Gen/ClientZone.h"
#include "Server/Common/Gen/Ids.h"
#include "Server/Common/Gen/Info.h"
#include "Server/Common/Gen/Packet.h"
#include "Server/Core/Src/Packet/ByteReader.h"
#include "Server/Core/Src/Packet/ByteWriter.h"
#include "Server/Core/Src/Packet/PacketVisit.h"

namespace Common
{
    // 이 존에서 빠지는 이유. 존 이동이면 받는 존이 보던 사람에게서 지우지 않고 고스트로 바꿔 남긴다.
    enum class ELeaveReason : uint8_t
    {
        // 접속 종료
        Disconnect = 0,
        // 다른 존으로 이동
        Handoff = 1,
    };

    // 플레이어 한 명을 이 존에 들여보내는 요청(W2ZEnterZone)의 머리. 어디로, 어느 좌표에.
    struct W2ZEnterZoneHead
    {
        static constexpr size_t kWireBytes = 12;   // 와이어 고정 크기(생성기 계산)

        // **목표 존.** 한 Zone 프로세스가 존 여러 개를 호스팅하므로 어디로 들어갈지 명시한다.
        ZoneId zoneId{};
        float x{};
        float y{};

        SERIALIZE_FIELDS(zoneId, x, y)
    };

    // 고스트 하나의 이번 틱 상태.
    struct GhostState
    {
        static constexpr size_t kWireBytes = 30;   // 와이어 고정 크기(생성기 계산)

        UnitAppearInfo unit{};
        // 존 이동 중이다(곧 옆 존의 진짜 유닛이 된다). 받는 존은 이 유닛이 다음 조각에서 빠져도 잠깐 남겨 둔다 --
        // 진짜로 들어오는 입장과 고스트가 빠지는 조각은 다른 길로 와서 순서가 갈릴 수 있고, 그 틈에 깜빡인다.
        bool handingOff{};

        SERIALIZE_FIELDS(unit, handingOff)
    };

    // 고스트에 대한 클라이언트 통지 하나(GhostNotifies 목록의 패킷, ZoneLinkPackets.h). 받는 존이 그 고스트를 보는 사람에게 같은 범위
    // (Near 또는 Near + Far)로 그대로 보낸다.
    struct GhostEvent
    {
        // 누구 둘레에 보낼까(공격이면 맞은 쪽)
        UnitId subject{};
        // 그 유닛 자리. World 가 받을 존을 고를 때 쓴다
        Position position{};
        // false = Near(3x3)에만, true = Near + Far(5x5)
        bool visibleRange{};
        uint16_t innerPacketId{};
        std::vector<std::byte> payload{};

        SERIALIZE_FIELDS(subject, position, visibleRange, innerPacketId, payload)
    };

    // 경계 너머 타격 하나(Docs/zone-boundary-combat.html). 공격자 존이 고스트를 대상으로 판정(생존·사거리 + 여유·쿨다운)을
    // 통과시킨 것을, 그 고스트를 보내 준 존(targetZone)에 넘긴다. 받는 존은 자기 적중처럼 다음 틱에 체력을 깎는다 --
    // 사거리는 다시 보지 않는다(판정은 공격자 존이 한다, 결정 ①). 위치는 판정에 쓴 값이고 통지에 그대로 실린다.
    struct GhostHit
    {
        static constexpr size_t kWireBytes = 41;   // 와이어 고정 크기(생성기 계산)

        UnitId attacker{};
        UnitId target{};
        // 대상의 원래 존. World 는 이 존에만 넘긴다
        ZoneId targetZone{};
        SkillId skill{};
        int32_t damage{};
        Position attackerAt{};
        Position targetAt{};

        SERIALIZE_FIELDS(attacker, target, targetZone, skill, damage, attackerAt, targetAt)
    };

    // 존이 자기 담당 사각형을 알려온다. World는 이 사각형만으로 라우팅하므로 존 배치 규칙
    // (격자든 CSV든)을 알 필요가 없다 -- 배치를 바꿔도 World 코드는 그대로다.
    //
    // 채널이 다르면 같은 zoneId 를 여러 프로세스가 등록한다. World 는 (zoneId, channel) 로 가른다.
    struct Z2WZoneRegister
    {
        static constexpr PacketId kPacketId = PacketId::Z2WZoneRegister;
        static constexpr size_t kWireBytes = 22;   // 와이어 고정 크기(생성기 계산)

        ZoneId zoneId{};
        ChannelId channel{};
        float xMin{};
        float xMax{};
        float yMin{};
        float yMax{};

        SERIALIZE_FIELDS(zoneId, channel, xMin, xMax, yMin, yMax)
    };

    // 플레이어 한 명을 이 존에 들여보내는 요청. 신규 입장과 핸드오프가 **같은 패킷**이다.
    // 머리(어디로, 어느 좌표에) 뒤에 **World 가 캐시하고 있는 그 플레이어의 콘텐츠**가 실린다.
    // 존은 Player 를 공통 값으로 만든 뒤 콘텐츠마다 이 본문에서 자기 필드만 꺼내 모델 칸을 채운다(PlayerContents::Init).
    //
    // **콘텐츠가 늘 때마다 여기에 한 줄이 는다.** 그 값은 **그 콘텐츠 파일의 Init 이 모델 생성자로만** 넣는다 -- 모델을 빈 채로 만들어 두고
    // 나중에 채우면 "아직 안 채워진 모델"을 누가 읽는 틈이 생긴다. Init 은 존에 넣기(TryAddUnit) 전에 끝나 다른 레인이 칸이 빈 Player 를 보지 못한다.
    //
    // **본문이 프레임 상한(1MB, limit.yml MaxFrameBodyBytes)을 넘지 않게 하는 것은 보내는 쪽(World) 몫이다** -- 우편함 통 수(mail.max_count)를 크게 잡으면
    // 넘을 수 있어서 World 가 최신 우편부터 예산 안까지만 싣는다(BasicProcessor::SendEnterZone).
    // 패킷은 읽고 쓰기만 한다.
    //
    // **왜 존이 DB 를 직접 안 읽고 World 가 실어 보내는가**: DB 로 나가는 관문을 World 하나로
    // 유지하기 위해서다. 존이 직접 읽기 시작하면 커넥션 관리가 두 프로세스로 갈리고, 나중에
    // 존이 올린 UnitOfWork 를 World 캐시와 대조해 위조를 거르는 자리가 사라진다.
    //
    // **이동 요청 전의 변경은 캐시에 들어 있다** -- 존이 올린 UnitOfWork 를 World 가 BASIC
    // 레인에서 계속 반영한다(BasicProcessor::HandleUnitOfWorkStream). 스트림과 핸드오프 요청이
    // 같은 TCP 링크로 오고 같은 주인(playerId)의 같은 레인에서 처리되므로, 요청 직전에 만든
    // 우편도 이미 캐시에 있다. 요청 **뒤에는** 떠난 존이 콘텐츠 잠금으로 변경을 막으므로 이
    // 스냅샷이 마지막 상태다(Unit::LockContentShared, BasicProcessor::HandleZoneTransfer 주석).
    //
    // 존이 다르면 World 가 떠난 존의 링크에 W2ZLeaveZone 도 보낸다 -- 안 보내면 그쪽에 Player 와
    // 우편함이 유령으로 남는다. 예외는 이동이 취소되어 원래 존으로 되돌아올 때뿐이고, 그때는
    // 살아 있는 Player 가 권위라 이 본문의 콘텐츠를 쓰지 않는다(ZoneProcessor::HandleEnterZone).
    struct W2ZEnterZone
    {
        static constexpr PacketId kPacketId = PacketId::W2ZEnterZone;

        W2ZEnterZoneHead head{};
        // 그 사람이 붙은 Gateway 링크의 World 쪽 세션 id. 존은 클라이언트행 통지를 이 값별로 묶고(Z2WClientBundle),
        // World 는 묶음을 풀지 않고 이 링크로 넘긴다. 존이 아는 것은 이 번호뿐이다(Gateway 를 직접 모른다).
        uint64_t gatewayLinkId{};
        // 그 사람의 직업(DB players.class_id). 존이 classes.csv 의 그 줄로 최대 HP·기본 공격을 정하고, 출현 통지의
        // variant 로 둘레에 알린다(ZoneProcessor::HandleEnterZone). 어디로 갈지가 아니라 그 사람의 성질이라 head 밖에 둔다.
        ECharacterClass characterClass{};
        // 레벨·경험치(DB players.level·exp, World LevelCache). 존이 levels.csv 의 그 줄로 최대 HP·피해 백분율을 정한다.
        LevelInfo level{};
        // 서버 봇이 조종하는 접속인가(World 가 로그인 때 정한다: 오프라인 토큰 로그인 = Offline, BotServer 가 알린 개발 봇 계정 = Dev).
        // 존은 None 이 아닌 사람의 상태 알림(C2ZBotState)만 받고 출현 정보에 싣는다. 존을 옮겨도 같이 간다.
        EBotKind botKind{};
        std::vector<MailInfo> mails{};
        std::vector<CurrencyInfo> currencies{};
        std::vector<ItemInfo> items{};
        // 접속 후 이동 거절 누적 횟수(Dead 제외). 떠난 존이 Z2WZoneTransfer 로 올린 값을 World 가 들고 있다가 싣는다 -- 존을 옮겨도 이어서 센다.
        uint32_t moveRejects{};

        SERIALIZE_FIELDS(head, gatewayLinkId, characterClass, level, botKind, mails, currencies, items, moveRejects)
    };

    // 존이 "이 플레이어가 내 사각형을 벗어났다"고 올린다. **앞 세 필드는 W2ZEnterZoneHead와 같지만
    // zoneId의 뜻이 반대다** -- 목표 존이 아니라 보내는 쪽(현재) 존이고, World 로그용일 뿐
    // 실제 라우팅 대상은 x/y로 정해진다. 그래서 구조체를 따로 둔다(ToEnterZoneHead가 그 경계다).
    struct Z2WZoneTransfer
    {
        static constexpr PacketId kPacketId = PacketId::Z2WZoneTransfer;
        static constexpr size_t kWireBytes = 16;   // 와이어 고정 크기(생성기 계산)

        // 보내는 쪽(현재) 존
        ZoneId zoneId{};
        float x{};
        float y{};
        // 이 사람의 접속 후 이동 거절 누적 횟수(W2ZEnterZone::moveRejects 로 다음 존에 넘어간다)
        uint32_t moveRejects{};

        SERIALIZE_FIELDS(zoneId, x, y, moveRejects)
    };

    // 이 존에서 그 사람을 빼라는 지시. 누구인지는 봉투가 말하고, 본문은 이유만 싣는다.
    // **이유는 World 가 정한다** -- 경계 너머로 가는 이동은 틱이 취소하고 위치가 존 안에 남으므로,
    // 존이 좌표만 보고는 존 이동과 접속 종료를 가릴 수 없다.
    struct W2ZLeaveZone
    {
        static constexpr PacketId kPacketId = PacketId::W2ZLeaveZone;
        static constexpr size_t kWireBytes = 1;   // 와이어 고정 크기(생성기 계산)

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
        static constexpr size_t kWireBytes = 4;   // 와이어 고정 크기(생성기 계산)

        // 응답한 존. 핸드오프로 떠난 존의 응답과 가르는 데 쓴다
        ZoneId zoneId{};

        SERIALIZE_FIELDS(zoneId)
    };

    // 한 틱 한 벌의 조각. 유닛이 많으면 여러 조각으로 나누고 마지막 조각에 last 를 세운다(받는 존은 그때 빠진 고스트를 지운다).
    // Z2W(존 → World)와 W2Z(World → 받을 존)가 같은 모양이다(FilterGhostSyncFor 가 고른다).
    // 한 조각의 상한: 상태 30바이트 x 160 = 4.7KB, 통지 최대 74바이트(머리 21 + GhostNotifies 중 가장 긴 공격 통지 53) x 32 = 2.4KB,
    // 타격 41바이트 x 24 = 1.0KB 로 한 조각이 8.1KB 남짓이고 프레임 본문 상한(1MB) 안이다(목록 상한은 본문 상한이 8KB 이던 때 정한 값 그대로, PacketFormatTest FullUnitAppearAndGhostSyncChunksFitInOneFrame,
    // EveryGhostNoticeFitsTheChunkBudget). 통지 본문(bytes)은 길이가 정해지지 않아 생성기 예산 검사는 하지 않는다.
    template <PacketId TPacketId>
    struct GhostSyncPacket
    {
        static constexpr PacketId kPacketId = TPacketId;
        static constexpr size_t kMaxUnits = 160;
        static constexpr size_t kMaxEvents = 32;
        static constexpr size_t kMaxHits = 24;

        // 보낸(원래) 존
        ZoneId zoneId{};
        ChannelId channel{};
        // 보낸 존의 틱 번호. 같은 틱의 조각은 같은 값이다
        uint64_t tickSeq{};
        // 보낸 존이 보낸 시각(system_clock, 마이크로초). 받는 존이 지연을 잰다
        int64_t sentAtUs{};
        bool last{};
        std::vector<GhostState> units{};
        std::vector<GhostEvent> events{};
        // 이 존의 사람이 옆 존 유닛(고스트)에게 한 타격
        std::vector<GhostHit> hits{};

        SERIALIZE_FIELDS(zoneId, channel, tickSeq, sentAtUs, last, units, events, hits)
    };

    using Z2WGhostSync = GhostSyncPacket<PacketId::Z2WGhostSync>;
    using W2ZGhostSync = GhostSyncPacket<PacketId::W2ZGhostSync>;

    // 존이 적용한 변경 묶음. 태스크는 Common::TaskRecord(info.yml) 목록이다.
    //
    // **전부 읽히지 않으면 실패다(부분 성공이 없다).** 예전에는 핸들러가 루프 안에서 읽다가
    // 잘리면 `break` 했는데, 그 루프가 이미 열린 트랜잭션(AutoSpCommands) 안이라 **앞쪽 태스크만
    // 커밋되고 뒤쪽은 조용히 사라졌다.** 우편 지급 + 골드 차감 중 차감만 남는 식이다. 해석을
    // 디스패치 앞(TryFromBytes)에 두면 잘린 스트림은 아무것도 적용하지 않고 버려진다.
    //
    // **모르는 kind 는 여기서 막지 않는다.** 길이 접두 덕에 건너뛸 수 있어서, 서버 버전이
    // 섞여도 아는 태스크는 정상 처리된다. "아는 종류인가"는 핸들러가 판단한다.
    struct Z2WUnitOfWorkStream
    {
        static constexpr PacketId kPacketId = PacketId::Z2WUnitOfWorkStream;

        int64_t requestId{};
        std::vector<TaskRecord> tasks{};

        SERIALIZE_FIELDS(requestId, tasks)
    };

    // Shared/Schema/world-zone.yml 패킷 하나를 풀어 visitor(패킷&)로 부른다. visitor 가 받지 않는 패킷·이 파일에 없는 id 는 NotHandled, 풀기 실패는 Malformed.
    template <typename TVisitor>
    [[nodiscard]] Core::EPacketVisit VisitWorldZonePacket(const PacketId id, const std::span<const std::byte> payload, TVisitor&& visitor)
    {
        switch (id)
        {
        case PacketId::Z2WZoneRegister: return Core::VisitPacketAs<Z2WZoneRegister>(payload, visitor);
        case PacketId::W2ZEnterZone: return Core::VisitPacketAs<W2ZEnterZone>(payload, visitor);
        case PacketId::Z2WZoneTransfer: return Core::VisitPacketAs<Z2WZoneTransfer>(payload, visitor);
        case PacketId::W2ZLeaveZone: return Core::VisitPacketAs<W2ZLeaveZone>(payload, visitor);
        case PacketId::Z2WLeaveZoneDone: return Core::VisitPacketAs<Z2WLeaveZoneDone>(payload, visitor);
        case PacketId::Z2WGhostSync: return Core::VisitPacketAs<Z2WGhostSync>(payload, visitor);
        case PacketId::W2ZGhostSync: return Core::VisitPacketAs<W2ZGhostSync>(payload, visitor);
        case PacketId::Z2WUnitOfWorkStream: return Core::VisitPacketAs<Z2WUnitOfWorkStream>(payload, visitor);
        default: return Core::EPacketVisit::NotHandled;
        }
    }
}
